/*
 * A sign-up in steps, and the question every data-entry form has to answer:
 * **what is wrong, and where**.
 *
 * ## Three layers of rules, each where it belongs
 *
 *   the field    `Signup.record`: Name is required and at most 60 characters,
 *                Country is one of six. The form is bound to the record
 *                (`Record: "Signup"` on the form, `DataField` on each control,
 *                `Bind(record)` here), so a value goes back when the person is
 *                done with the control -- Enter or leaving it -- and a value
 *                the field refuses leaves the record as it was and marks the
 *                control: `control.Error` is the field's own sentence.
 *   the record   `Validate()`: what is wrong with what it holds *now* -- a
 *                required field nobody has filled in yet is not a refusal,
 *                since nothing was typed, but it is still wrong.
 *   the form     what no field can say about itself: an address that looks
 *                like one, an age of 18 or more, the terms accepted.
 *
 * *Next* asks all three about the fields of the step it is on, and goes on
 * only when nothing answers. The first complaint is said under the step, and
 * the control it is about gets the focus -- the person is taken to the
 * problem, not told to find it.
 *
 * ## The keyboard
 *
 * *Next* is the window's default button (`Default: true`), so Enter in any
 * field moves on; *Cancel* is `Cancel: true`, so Escape leaves. The steps are
 * a `Switcher` with no strip (`Strip: "None"`): a stack only the buttons
 * turn, which is what a wizard is. Each label names its control (`For`), so a
 * screen reader says *Email* when the focus arrives in the field beside it.
 *
 *   bintana examples/wizard
 *   bintana examples/wizard --selftest
 */
"use strict";

const STEPS = [
    { title: "Who you are", fields: ["Name", "Email", "Born"], first: "TxtName" },
    { title: "Where you live", fields: ["Country", "City", "Phone"], first: "CmbCountry" },
    { title: "The fine print", fields: ["Terms", "News"], first: "ChkTerms" },
    { title: "Check and finish", fields: [], first: "BtnNext" },
];

class WizardForm extends Form {

    Form_Open() {
        this.test = Application.Arguments.includes("--selftest");
        this.signup = new Signup();
        this.Bind(this.signup);
        this.go(0);
        if (this.test) Timer.After(0, () => this.selfTest());
    }

    /* --- moving ------------------------------------------------------------ */

    go(step) {
        this.step = step;
        Steps.Current = step;
        LblStep.Text = Locale.Text("Step {0} of {1} · {2}", step + 1, STEPS.length,
                                   Locale.Text(STEPS[step].title));
        Progress.Value = step + 1;
        BtnBack.Enabled = step > 0;
        BtnNext.Text = step === STEPS.length - 1 ? Locale.Text("Sign up") : Locale.Text("Next");
        LblError.Text = "";
        if (step === STEPS.length - 1) this.summary();
        this[STEPS[step].first].SetFocus();
    }

    BtnBack_Click()   { this.go(this.step - 1); }
    BtnCancel_Click() { this.Close(); }

    BtnNext_Click() {
        if (this.step === STEPS.length - 1) { this.finish(); return; }

        const wrong = this.problems(this.step);
        if (wrong.length) {
            const [first] = wrong;
            LblError.Text = wrong.length > 1
                ? Locale.Text("{0} (and {1} more)", first.text, wrong.length - 1)
                : first.text;
            if (first.control) first.control.SetFocus();
            return;
        }
        this.go(this.step + 1);
    }

    /* --- what is wrong ----------------------------------------------------- */

    /*
     * Everything wrong with one step, in the order of its fields, each as
     * `{ text, control }`. The three layers in the header, asked in turn:
     * the refusal on the control, the record's complaint about the field,
     * then the rules only the form knows.
     */
    problems(step) {
        const out = [];
        const complaints = this.signup.Validate();

        for (const field of STEPS[step].fields) {
            const control = this.controlOf(field);
            if (control && control.Error) {
                out.push({ text: control.Error, control });
                continue;
            }
            const said = complaints.find((c) => c.startsWith(`${field} `));
            if (said) {
                out.push({ text: said, control });
                continue;
            }
            const rule = this.rule(field);
            if (rule) out.push({ text: rule, control });
        }
        return out;
    }

    /* The rules a field cannot state about itself. */
    rule(field) {
        const s = this.signup;
        if (field === "Email" && !new Regex(/^[^@\s]+@[^@\s]+\.[^@\s.]+$/).IsMatch(s.Email))
            return Locale.Text("Email does not look like an address: it wants a name, an @ and a domain.");
        if (field === "Born" && s.Born && WizardForm.age(s.Born) < 18)
            return Locale.Text("The sign-up is for people of 18 or more.");
        if (field === "Terms" && !s.Terms)
            return Locale.Text("The terms have to be accepted to sign up -- they bind you to nothing.");
        return "";
    }

    /* Whole years from a `"YYYY-MM-DD"` to today: a birthday not yet reached
     * this year has not counted. */
    static age(born) {
        const [y, m, d] = born.split("-").map(Number);
        const now = new Date();
        let years = now.getFullYear() - y;
        if (now.getMonth() + 1 < m || (now.getMonth() + 1 === m && now.getDate() < d)) years--;
        return years;
    }

    controlOf(field) {
        return this.Controls.find((c) => c.DataField === field) || null;
    }

    /* --- the end ----------------------------------------------------------- */

    /* What will be sent, as the person will want to read it back. The values
     * are the person's own text, so they are escaped before going into
     * markup: a name with an `&` or a `<` in it is a name, not a tag. */
    summary() {
        const s = this.signup;
        const row = (label, value) =>
            `<b>${Text.EscapeMarkup(Locale.Text(label))}</b>  ${Text.EscapeMarkup(value || "—")}`;
        LblSummary.Text = [
            row("Name", s.Name),
            row("Email", s.Email),
            row("Born", s.Born ? Locale.Date(s.Born) : ""),
            row("Country", s.Country),
            row("City", s.City),
            row("Phone", s.Phone),
            row("News", s.News ? Locale.Text("yes, monthly") : Locale.Text("no")),
        ].join("\n");
    }

    finish() {
        const path = this.test
            ? Path.Join(Environment.TempDirectory, `wizard-selftest-${Environment.ProcessId}.json`)
            : Path.Join(Application.DataDirectory, "signup.json");
        File.SaveJson(path, this.signup);
        this.saved = path;
        if (!this.test) Message.Info("Signed up. What was sent is in\n{0}", path);
        this.Close();
    }

    /* --- --selftest -------------------------------------------------------- */

    /*
     * The wizard driven through its controls: values typed and confirmed with
     * the event the binding listens to (`Activate`, `Select`, `Change`,
     * `Click` -- raised with `Emit`, as the control raises them), and *Next*
     * pressed where it must refuse and where it must go on.
     */
    selfTest() {
        Application.OnError = (message) => {
            Logger.Error(`wizard: ${message}`);
            Application.Quit(1);
        };
        const wrong = [];
        const check = (what, ok) => { if (!ok) wrong.push(what); };
        const type = (control, text) => { control.Text = text; control.Emit("Activate"); };

        BtnNext.Click();
        check("Next refuses an empty first step", Steps.Current === 0);
        check("saying what is missing first", LblError.Text.startsWith("Name is required"));

        type(TxtName, "Ana");
        type(TxtEmail, "ana-at-example");
        DtBorn.Value = "2001-05-04";
        DtBorn.Emit("Change");
        BtnNext.Click();
        check("an address without an @ is refused", Steps.Current === 0 &&
                                                   LblError.Text.startsWith("Email does not look"));

        type(TxtEmail, "ana@example.org");
        type(TxtName, "x".repeat(61));
        check("a name too long is refused by the field, on the control",
              TxtName.Error !== "" && this.signup.Name === "Ana");
        type(TxtName, "Ana & Co");
        BtnNext.Click();
        check("a step with nothing wrong goes on", Steps.Current === 1);

        CmbCountry.Text = "Uruguay";
        CmbCountry.Emit("Select");
        type(TxtCity, "Montevideo");
        BtnNext.Click();
        check("the optional phone stays optional", Steps.Current === 2);

        BtnNext.Click();
        check("the terms must be accepted", Steps.Current === 2 &&
                                            LblError.Text.startsWith("The terms"));
        ChkTerms.Active = true;
        ChkTerms.Emit("Click");
        SwNews.Active = true;
        SwNews.Emit("Click");
        BtnNext.Click();
        check("then the summary", Steps.Current === 3);
        check("with the name escaped in its markup", LblSummary.Text.includes("Ana &amp; Co"));

        BtnBack.Click();
        check("Back goes back, keeping what was chosen", Steps.Current === 2 && ChkTerms.Active);
        BtnNext.Click();
        BtnNext.Click();
        const sent = File.LoadJson(this.saved);
        check("Sign up writes the record", sent.Name === "Ana & Co" && sent.Country === "Uruguay" &&
                                           sent.News === true && sent.Born === "2001-05-04");
        File.Delete(this.saved);

        Console.WriteLine(wrong.length ? `wizard: wrong: ${wrong.join("; ")}` : "wizard: ok");
        Application.Quit(wrong.length ? 1 : 0);
    }
}
