/*
 * A game that runs in real time: the window around `Game.js`.
 *
 * ## The loop
 *
 * A `Timer` ticks about sixty times a second, and each tick is one step of
 * the game and one frame. A timer is not a clock, though -- a tick can come
 * late, and two can come close together -- so the step is not *a sixtieth of
 * a second*: it is what a `Stopwatch` measured since the last tick, held to
 * at most a twentieth so a long stall (the window dragged, the machine busy)
 * does not teleport the rain. `Redraw` then asks the `DrawingArea` for a new
 * frame, and `Sky_Draw` paints the state as it is.
 *
 * ## The keys
 *
 * A game wants to know which keys are **down**, not which were pressed:
 * holding → must keep the basket moving. `Form_KeyPress` notes a key as down
 * and `Form_KeyRelease` as up, and each step reads the set. Returning `true`
 * from `KeyPress` says the key was used, so an arrow does not also move the
 * focus somewhere. **When the window loses the focus the keys are let go**
 * -- a key released over another window never arrives here -- and the game
 * pauses (`Form_Deactivate`), which is what a person who switched windows
 * expects.
 *
 * ## The colours
 *
 * The frame says whether the theme is dark (`p.Dark`), and the drawing picks
 * its colours from that each time it paints, so switching the desktop to dark
 * mid-game repaints the sky.
 *
 *   bintana examples/catch
 *   bintana examples/catch --selftest
 */
"use strict";

const FRAME_MS = 16;
const STEP_MAX = 0.05;

class CatchForm extends Form {

    Form_Open() {
        this.test   = Application.Arguments.includes("--selftest");
        this.down   = new Set();
        this.paused = false;
        this.flash  = 0;              /* seconds the last hit stays red */
        this.best   = this.test ? 0 : Settings.Get("best", 0);
        this.game   = new Game();

        this.clock = new Stopwatch().Start();
        this.loop  = Timer.Every(FRAME_MS, () => this.tick());
        this.show();

        if (this.test) Timer.After(0, () => this.selfTest());
    }

    Form_Close() {
        this.loop.Stop();
        return false;
    }

    /* --- the loop ---------------------------------------------------------- */

    tick() {
        const dt = Math.min(STEP_MAX, this.clock.Elapsed / 1000);
        this.clock.Reset().Start();
        if (this.paused) return;

        const move = (this.down.has("right") ? 1 : 0) - (this.down.has("left") ? 1 : 0);
        const said = this.game.step(dt, move);
        if (said === "hit") this.flash = 0.25;
        this.flash = Math.max(0, this.flash - dt);
        if (said) this.show();
        if (said === "over") this.ended();
        Sky.Redraw();
    }

    ended() {
        if (this.game.score > this.best) {
            this.best = this.game.score;
            if (!this.test) Settings.Set("best", this.best);
        }
        this.show();
    }

    show() {
        const g = this.game;
        LblScore.Text = Locale.Plural("{0} drop", "{0} drops", g.score);
        LblLives.Text = "♥".repeat(Math.max(0, g.lives)) + "♡".repeat(3 - Math.max(0, g.lives));
        LblBest.Text  = Locale.Text("best {0}", this.best);
    }

    /* --- the keys ---------------------------------------------------------- */

    /* A key's name, as the game thinks of it: two spellings for each way. */
    static direction(key) {
        if (key === "Left" || key === "a" || key === "A") return "left";
        if (key === "Right" || key === "d" || key === "D") return "right";
        return "";
    }

    Form_KeyPress(key) {
        const way = CatchForm.direction(key);
        if (way) {
            this.down.add(way);
            return true;
        }
        if (key === "p" || key === "P" || key === "Escape") {
            this.pause(!this.paused);
            return true;
        }
        if (key === "n" || key === "N") {
            this.game.reset();
            this.pause(false);
            this.show();
            return true;
        }
        return false;
    }

    Form_KeyRelease(key) {
        const way = CatchForm.direction(key);
        if (way) this.down.delete(way);
    }

    Form_Deactivate() {
        this.down.clear();
        this.pause(true);
    }

    pause(on) {
        this.paused = on;
        Sky.Redraw();
    }

    /* --- drawing ----------------------------------------------------------- */

    /* The world (400 × 600) scaled to fit the area, centred, and painted in
     * the theme's light or dark. */
    Sky_Draw(p, width, height) {
        const g = this.game;
        const scale = Math.min(width / WORLD_W, height / WORLD_H);
        const ox = (width - WORLD_W * scale) / 2, oy = (height - WORLD_H * scale) / 2;

        p.Translate(ox, oy);
        p.Scale(scale);

        p.Color = this.flash > 0 ? (p.Dark ? "#5c1a1a" : "#f8d7d7")
                                 : (p.Dark ? "#1e2a3a" : "#e8f1fb");
        p.Rectangle(0, 0, WORLD_W, WORLD_H);
        p.Fill();

        for (const it of g.items) {
            if (it.hail) {
                p.Color = p.Dark ? "#deddda" : "#9a9996";
                p.Arc(it.x, it.y, 8, 0, 360);
                p.Fill();
            } else {
                /* A drop: a circle with a point on top. */
                p.Color = p.Dark ? "#62a0ea" : "#1c71d8";
                p.Arc(it.x, it.y, 6, 0, 180);
                p.LineTo(it.x, it.y - 14);
                p.Fill();
            }
        }

        p.Color = p.Dark ? "#f6d32d" : "#c64600";
        p.Rectangle(g.basket - BASKET_W / 2, BASKET_Y, BASKET_W, 14);
        p.Fill();

        const say = g.over ? Locale.Text("Game over -- N for another")
                  : this.paused ? Locale.Text("Paused -- P to go on") : "";
        if (say) {
            p.Color = p.Dark ? "white" : "black";
            p.Font = "Sans Bold 18";
            p.Text(say, 0, WORLD_H / 2 - 20, { Width: WORLD_W, Align: "Center" });
        }
    }

    /* --- --selftest -------------------------------------------------------- */

    /*
     * Two halves. The game on its own, with the rain placed where the test
     * wants it: caught, missed, hailed on, over. Then the window: keys held
     * through the form's own events, raised with `Emit` the way the toolkit
     * raises them, and the pause a lost focus brings.
     */
    selfTest() {
        Application.OnError = (message) => {
            Logger.Error(`catch: ${message}`);
            Application.Quit(1);
        };
        const wrong = [];
        const check = (what, ok) => { if (!ok) wrong.push(what); };

        const g = new Game(() => 0.5);          /* every item falls in the middle */
        g.step(1, 0);
        check("the first item comes after a second", g.items.length === 1);
        for (let i = 0; i < 200 && g.score === 0; i++) g.step(0.05, 0);
        check("a drop that falls into the basket is a point", g.score === 1);
        g.basket = 50;
        g.items = [{ x: 350, y: 500, hail: false }];
        for (let i = 0; i < 40; i++) g.step(0.05, -1);
        check("the basket stops at the edge", g.basket === BASKET_W / 2);
        check("and a drop it was not under falls past", g.score === 1);
        g.basket = 200;
        g.items = [{ x: 200, y: 555, hail: true }];
        g.step(0.1, 0);
        check("hail caught costs a life", g.lives === 2);
        g.lives = 1;
        g.items = [{ x: 200, y: 555, hail: true }];
        check("the last life ends it", g.step(0.1, 0) === "over" && g.over);
        check("and nothing moves after", g.step(1, 1) === "" && g.basket === 200);

        this.game.reset();
        const start = this.game.basket;
        this.Emit("KeyPress", "Right", false, false, false);
        Timer.After(250, () => {
            check("holding → moves the basket right", this.game.basket > start + 40);
            this.Emit("KeyRelease", "Right", false, false, false);
            const stopped = this.game.basket;
            Timer.After(150, () => {
                check("letting go stops it", this.game.basket === stopped);
                this.Emit("KeyPress", "Left", false, false, false);
                this.Emit("Deactivate");
                check("losing the focus pauses, and lets go of the keys",
                      this.paused && this.down.size === 0);
                Console.WriteLine(wrong.length ? `catch: wrong: ${wrong.join("; ")}` : "catch: ok");
                Application.Quit(wrong.length ? 1 : 0);
            });
        });
    }
}
