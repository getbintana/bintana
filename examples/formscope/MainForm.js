/*
 * The form scope, proven on the real form.
 *
 * Every name below that comes from MainForm.form -- Lbl, Txt, Btn, Panel1,
 * LblInner -- is written bare.  `this.` still works and is used where the
 * point is the form itself, a control made in code, or a name the `.form`
 * does not declare.  Run it with:
 *
 *     tests/try.sh examples/formscope
 *
 * It checks itself and exits 0 or 1, so it is a probe and not only a demo.
 */
class MainForm extends Form {

    /* A class field initializer runs at the constructor's moment: no scope. */
    fieldType = typeof Lbl;

    /*
     * The constructor is before the controls exist, and its `this` is a form
     * still being made: no form scope.  `this.Lbl` is set here so a leaked
     * scope would answer "object" instead of the honest "undefined".
     */
    constructor() {
        super();
        this.Lbl = { Text: "constructor" };
        this.ctorType = typeof Lbl;
    }

    Form_Open() {
        let ok = true;

        const check = (what, got, want) => {
            if (got !== want) {
                Logger.Error("formscope:", what, "-- got", got, "want", want);
                ok = false;
            }
        };

        /* Read and write through a bare name. */
        Txt.Text = "hola";
        Lbl.Text  = Txt.Text;
        check("read/write", Lbl.Text, "hola");

        /* A compound assignment goes through the same property: the control
         * is the object, not a copy of it. */
        Lbl.Text += "!";
        check("compound", Lbl.Text, "hola!");

        /* A call on a control, and the control stays the receiver. */
        check("call", Btn.EventNames().length > 0, true);
        Btn.SetFocus();

        /* A control nested in a panel is declared by the same `.form`. */
        LblInner.Text = "adentro";
        check("nested", LblInner.Text, "adentro");

        /* A part is a name too: `Clock` is the Timer in `components`. */
        Clock.Delay = 5000;
        check("part", Clock.Delay, 5000);

        /* A function declared in the method sees the form too: the binding is
         * lexical and not `this`, so a plain function is as good as an arrow. */
        function throughFunction() { Lbl.Text = "funcion"; }
        throughFunction();
        check("nested function", Lbl.Text, "funcion");

        (() => { Lbl.Text = "arrow"; })();
        check("arrow", Lbl.Text, "arrow");

        /* `this.` is still the form, and still the way to say "the form". */
        check("this", this.Lbl.Text, "arrow");

        /* A control made in code is a property, not a `.form` name. */
        this.Extra = new Button();
        this.Extra.Text = "extra";
        this.Add(this.Extra);
        check("made in code", this.Extra.Text, "extra");
        check("not a form name", typeof Extra, "undefined");

        /* A local wins.  The declaration is read before the use, which is the
         * case the compiler can answer without a second pass. */
        this.LocalWins(check);

        /* ...and so does a parameter, by the same rule. */
        this.ParamWins({ Text: "param" }, check);

        /* A form name is a property key like any other; it is not rewritten
         * when it is not a reference. */
        const bag = { Lbl: 7 };
        check("object key", bag.Lbl, 7);

        /* ...and it is read-only: replacing or deleting the control is said
         * where it is written, not done to the form.  `CheckSource` is the
         * compiler's answer without running anything. */
        const refused = (source, needle) => {
            const bad = Application.CheckSource(source);
            return bad !== null && bad.Message.includes(needle);
        };
        check("assignment refused",
              refused("class MainForm extends Form { M() { Btn = 1; } }",
                      "read-only"), true);
        check("delete refused",
              refused("class MainForm extends Form { M() { delete Btn; } }",
                      "cannot delete"), true);
        check("for refused",
              refused("class MainForm extends Form { M() { for (Btn of []) {} } }",
                      "read-only"), true);

        /* A class with no `.form` has no form scope: `Lbl` is an ordinary free
         * name there, even though an instance has a property with that name. */
        const plain = new Plain();
        check("no .form", plain.Probe(), "undefined");

        /* A class declared inside a form method is another `this`; it does not
         * inherit the outer form's names. */
        class Inner {
            constructor() { this.Lbl = { Text: "inner" }; }
            Probe() { return typeof Lbl; }
        }
        const inner = new Inner();
        check("nested class", inner.Probe(), "undefined");

        /* The constructor runs before the controls exist and is not a form
         * method; it must not see the scope either. */
        check("constructor", this.ctorType, "undefined");

        /* A class field is initialized at the same moment. */
        check("field initializer", this.fieldType, "undefined");

        /* Neither does a static method of the form: its `this` is the class,
         * and `typeof Btn` must not see the instance's control. */
        check("static", MainForm.ProbeStatic(), "undefined");

        Timer.After(80, () => {
            Logger.Info(ok ? "formscope: PASS" : "formscope: FAIL");
            Application.Quit(ok ? 0 : 1);
        });
    }

    LocalWins(check) {
        const Lbl = { Text: "local" };
        check("local wins", Lbl.Text, "local");
        check("local did not touch the control", this.Lbl.Text, "arrow");
    }

    ParamWins(Lbl, check) {
        check("parameter wins", Lbl.Text, "param");
        check("parameter did not touch the control", this.Lbl.Text, "arrow");
    }

    /* Named like a control on purpose: a static member is the class's, and the
     * scope must not turn this read into `this.Btn`. */
    static Btn = 42;

    static ProbeStatic() {
        return typeof Btn;
    }
}

/* The control is a property of the form, not of a class that has no `.form`. */
class Plain {
    constructor() {
        this.Lbl = { Text: "plain" };
    }

    Probe() {
        return typeof Lbl;
    }
}
