/* What stops the program before its first line, and an event no control has.
 * `expected.txt` is what check says; the rest of this file is what it must not
 * say. */
import { HERE } from "./Kept.js";
import { x } from "./Missing.js";
import { y } from "./Kept";
import "./Aside.js";
// import "./Commented.js";

class Main extends Form {
    Form_Open() {
        const btn = new Button();
        btn.On("Click", () => {});
        btn.On("Clik", () => x + y + HERE);
        const text = 'btn.On("Clik", f)';

        let one = new Button();
        one = new TextBox();
        one.On("Change", () => text);

        for (const c of [btn, one]) c.On("Change", null);
        this.wire(btn);
    }

    wire(btn) { btn.On("Activate", () => {}); }

    later() {
        const box = new TextBox();
        box.On("Activated", () => {});
    }
}
