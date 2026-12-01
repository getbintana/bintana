/*
 * The form that uses the subclass.
 *
 * Run it with `--selftest` and it checks that the runtime built a real
 * `NameList` and that its method refilled the list, then quits.  Open the
 * project in the IDE and `MainForm.form` is drawn as a `ListBox`, because the
 * designer read the `extends` instead of running `NameList.js`.
 */
"use strict";

class MainForm extends Form {

    Form_Open() {
        if (!Application.Arguments.includes("--selftest")) return;

        Names.Refill(["Dani", "Eva"]);

        const ok = Names instanceof NameList &&
                   Names.Count === 2 &&
                   Names.Index === 0 &&
                   Names.Text === "Dani";

        Console.WriteLine(ok ? "subclass: ok" : "subclass: failed");
        Application.Quit(ok ? 0 : 1);
    }

    BtnRefill_Click() {
        Names.Refill(["Dani", "Eva", "Fer"]);
        LblStatus.Text = `${Names.Count} names`;
    }
}
