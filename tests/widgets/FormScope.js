/*
 * The form scope, proven on a real form.
 *
 * `WidgetsForm`'s `testFormScope` constructs this form and calls `SelfCheck`
 * with its `eq`; every assertion below is a line of the suite. The names that
 * come from `FormScope.form` -- `Lbl`, `Txt`, `Btn`, `Panel1`, `LblInner`,
 * the `Clock` part, the menu items and the action -- are written bare on purpose, and `this.` is used where
 * the point is the form itself, a control made in code, or a name the `.form`
 * does not declare.
 */
class FormScope extends Form {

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

    /* Every check is the caller's: the suite passes `eq`, so a failure names
     * the assertion in the run. */
    SelfCheck(check) {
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

        /* A control nested in a panel is declared by the same `.form`. */
        LblInner.Text = "adentro";
        check("nested", LblInner.Text, "adentro");

        /* A part is a name too: `Clock` is the Timer in `components`. */
        Clock.Delay = 5000;
        check("part", Clock.Delay, 5000);

        /* And so are a menu item, one of a control's own menu, a table's
         * heading item and an action. */
        MnuSave.Enabled = false;
        check("menu item", this.MnuSave.Enabled, false);
        check("a control's menu item", MnuCopy === this.MnuCopy && !!MnuCopy, true);
        check("a heading's menu item", MnuHide === this.MnuHide && !!MnuHide, true);
        ActDelete.Enabled = false;
        check("action", this.ActDelete.Enabled, false);

        /* A function declared in the method sees the form too: the binding is
         * lexical and not `this`, so a plain function is as good as an arrow. */
        function throughFunction() { Lbl.Text = "funcion"; }
        throughFunction();
        check("nested function", Lbl.Text, "funcion");

        (() => { Lbl.Text = "arrow"; })();
        check("arrow", Lbl.Text, "arrow");

        /* `this.` is still the form, and still the way to say "the form". */
        check("this", this.Lbl.Text, "arrow");

        /* A parameter default has no `<form>` local yet; it reads the control
         * off the form's `this`, as does an arrow in it. */
        this.ParamDefaults(check);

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
         * where it is written, not done to the form.  `Source.Check` is the
         * compiler's answer without running anything. */
        const refused = (source, needle) => {
            const bad = Source.Check(source);
            return bad !== null && bad.Message.includes(needle);
        };
        check("assignment refused",
              refused("class FormScope extends Form { M() { Btn = 1; } }",
                      "read-only"), true);
        check("delete refused",
              refused("class FormScope extends Form { M() { delete Btn; } }",
                      "cannot delete"), true);
        check("assignment to a menu item refused",
              refused("class FormScope extends Form { M() { MnuSave = 1; } }",
                      "read-only"), true);
        check("for refused",
              refused("class FormScope extends Form { M() { for (Btn of []) {} } }",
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
        check("static", FormScope.ProbeStatic(), "undefined");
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

    /* No `<form>` local is bound while parameter expressions run, so a bare
     * control there is read off the form's `this`; an arrow in a default has
     * the same `this`, and a function in the body still captures the local. */
    ParamDefaults(check, x = Lbl.Text, cb = () => Lbl.Text,
                  { y = Lbl.Text } = {}) {
        check("parameter default", x, "arrow");
        check("arrow in parameter default", cb(), "arrow");
        check("destructuring default", y, "arrow");
        const through = function (z = Lbl.Text) { return z; };
        check("function in the body", through(), "arrow");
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
