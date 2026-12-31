# The form scope: a form's names in its methods

**Adopted 2026-11-26, second pass 2026-11-28.** Inside an instance method of a
form or a component, the names its `.form` declares are in scope: `Btn1.Text`,
not `this.Btn1.Text`. The runtime has it, the `bintana-llm` guide teaches it and
the tree uses the bare names. This note keeps why it was done, what was
rejected, how it was built, what was measured and the traps it found.

## Why a language change and not a convention

Choosing JavaScript and QuickJS was pragmatic -- not building a language from
scratch -- and never a promise to take all of JavaScript's semantics. Bintana
was already a dialect: a file with `export` reaches every other file without an
`import`. `this.` was not a consequence of the form model; it was the
consequence of the language having no form scope. The question was whether the
form model should own name resolution the way the module model does, and the
answer was yes.

The go/no-go criteria were set before the spike: the code reads clearly better
and not only shorter; the compiler patch is bounded and the debugger supports
it; collisions are rare or have a clear policy; the cost does not show; and the
rule fits in one paragraph:

> Inside an instance method of a form or component, the names its `.form`
> declares are in scope. Locals and parameters win; `this.` is for the form
> itself, for controls made in code and for everything the `.form` does not
> declare. Constructors, static methods, field initialisers and `On` handlers
> have no form scope.

## What was rejected

- **A dynamic lookup** (every free name in a form method looks at `this` first,
  then outward): a typo becomes a run-time error, precedence is dynamic and each
  name costs a lookup. The built design is static: the names are known when the
  file compiles.
- **Rewriting the source in the loader** (free identifiers to `this.Name` before
  compiling): needs a full scope analysis to spare locals, the debugger and
  `Source.Check` would have to repeat it, and the columns move. Last resort, not
  needed.
- **Globals** (`globalThis.Btn1 = widget`): forms and instances collide,
  controls live until the process ends, components are impossible, and
  `globalThis` is gone.
- **`with (this)`**: class bodies are strict, the scope is dynamic and a typo is
  silent.
- **Fields generated from the `.form`**: a class field is not a binding, so
  `Btn1` would still not be in a method's scope.
- **`const { Btn1, Btn2 } = this;`**, **`Form.Get("Btn1")`** or a diagnostic
  with a quick fix: they work without touching the language, but none is the
  model, and none gives completion or a name check of the bare names.

## What runs

`tests/widgets`' `FormScope` is a real form with five controls, a nested panel
and a `Timer` as a part. Its methods write the `.form`'s names bare:

```js
SelfCheck(check) {
    Txt.Text = "hola";
    Lbl.Text  = Txt.Text;
    LblInner.Text = "adentro";
    Clock.Delay = 5000;
}
```

`WidgetsForm` builds it and hands it its `eq`; each case is an assertion of the
suite, not a run of its own:

```sh
./tests/run.sh widgets FormScope            # the test, on an Xvfb
./build/bintana check tests/widgets         # the project, no window
```

What it asserts, all with the real compiler and the form loaded:

| case | what it proves |
|---|---|
| read and write | `Txt.Text` and `Lbl.Text` |
| compound assignment | `Lbl.Text += "!"` |
| call | `Btn.EventNames()` |
| nested control | `LblInner` inside `Panel1` |
| part | `Clock`, the `Timer` in `components` |
| nested function | a plain `function` sees the form |
| arrow | an arrow sees the form |
| `this.` | is still the form |
| local | `const Lbl` wins and does not touch the control |
| parameter | `ParamWins(Lbl)` wins |
| control made in code | `this.Extra` exists; bare `Extra` does not |
| object key | `{ Lbl: 7 }` is not rewritten |
| read-only | `Btn = 1` and `delete Btn` are refused at compile time |
| no `.form` | a class with no `.form` has no scope |
| nested class | a class inside a method does not inherit the scope |
| constructor and static | have no scope |

The test keeps both spellings on purpose: its self-check proves `this.Lbl` and
`Lbl` side by side, and migrating it would delete the case.

## How it is made

- **Fork patch 22.** `quickjs.h` gains `JS_SetFormScopeHandler`: the parser
  asks, per class, which names its `.form` declares. In the class body it keeps
  them as atoms; in each instance method it adds a hidden variable `<form>`,
  initialises it from `this` on entry, and compiles a bare `.form` name as
  `<form>.Name`. `<form>` is not an identifier the lexer can produce, so it
  collides with nothing.
- **Runtime.** `bta_form_scope_install` (in `bta_form.c`) walks the project and
  its libraries once, reads every `.form` before the first `.js` compiles, and
  builds `class -> names`. It also builds the **reserved set**: the top-level
  declarations of every source (`bta_symbols`, the IDE's own parser) plus the
  runtime's names. A broken `.form` is skipped; the loader reports it when it is
  used. `bta_form_scope_clear` takes the handler out before the context.
- **Two `.form`s with one short name.** The handler receives the file being
  compiled and picks the **sibling** `.form`, so two modules' `Part`,
  each with its own form, do not share names.
- **A class with no `.form` has its parent's names**, because that is the form it
  is built from. The parser meets a class before the file its parent is in, so
  the answer cannot come from the compile: `form_scope_heritage` reads what each
  class extends off the same symbols the reserved set is read from, following
  an `import` to the file and the name behind it. A class with **no name** has
  none to be asked by: its methods reach an inherited control through `this.`.
- **The same bytecode as `this.`.** `Btn1.Text` compiles to `get_loc <form>;
  get_field Btn1; get_field Text`, the same property read as `this.Btn1.Text`.
  All a call pays is a `push_this` and a `put_loc` for the hidden variable;
  there is no lookup by name at run time.
- **Read-only.** A bare name is a read: `Btn1.Text = ...` yes, but
  `Btn1 = ...`, `Btn1++`, `delete Btn1` and `for (Btn1 of ...)` (its head is an
  assignment on every turn) are refused where they are written, with a sentence
  that says `this.Btn1` if the property really is to be replaced. The first
  design compiled the assignment to `this.Name`; the review preferred the
  refusal, and changing it back is deleting the refusing block.
- **`new` does not rewrite.** A control is an object and never a constructor:
  `new Config()` is the project's class even when the form has a part `Config`.
  Without the exception `examples/uptime` (`new Config`) and `tests/widgets`
  (`new Split`) broke.
- **A reserved name cannot be a control.** A control named like a class, a
  function, a top-level `const`/`let`/`var`, an `import`/`export` or a runtime
  name stops the `.form` from loading:
  `MainForm.form: 'Config' is also a class in Config.js: rename the control`.
  The precedence table the design proposed (warn on a project name, refuse a
  runtime one) ended on the loud side for both: an outside name is never
  shadowed in silence. Locals inside a function are left out of the set by
  their function's span.
- **The check reports it first.** `lib/check/Names.js` reports the collision on
  the `.form` with the runtime's pair of names (`Names.formReserved`), and its
  `formFile` keeps a form name in the form's own file from being reported as a
  forgotten `this.` -- a typo (`Labl1`) still warns.
  `Source.Check(text, class, names)` compiles a form's file **with
  its names**, so `Btn = 1` is the compiler's error in the editor.
- **The IDE.** Completion offers the `.form`'s names bare between the locals and
  the globals (`Completion.formControls`, in the compiler's order). Rename moves
  bare references through `Source.FormUses`, which says at which line and
  column a bare name is the control, so the refactor touches no local, static,
  constructor, string or comment.
- **The debugger.** The `.form`'s class stays in the function's bytecode;
  `JS_DebugEval` asks the handler for its names, reads the hidden `<form>` (a
  local of the method or a closure variable of a nested function) and passes
  them as the expression's parameters after its own names, so a local still
  wins. `JS_DebugLocals` does not list the controls: the panel shows `this`, and
  the immediate window understands `Lbl.Text`.

- **Menu items and actions are names too** (2026-12-28), a control's `Menu` and a
  table's `HeaderMenu` included. They were left out at first, and
  `MnuSave.Enabled = false` was a `ReferenceError` beside a `BtnSave` that
  worked, with `bintana check` silent. 203 projects were checked before: no menu
  item or action takes a name of its program. A menu assigned in code
  (`Tree.Menu = [...]`) is not in the `.form`, and its items stay `this.`.

## Measured

- **Demand.** 113 versioned `.form` + `.js` pairs; **2,602** uses of
  `this.<a control of the file's own .form>` (IDE 662, examples 961, tests 820,
  lib 159).
- **Collisions.** One control name against a runtime global (`Message`, in
  `GitForm`), four against project declarations (`Board`, `Config`, `Files`,
  `Line`).
- **Patch size.** 368 lines in the fork: 345 in `quickjs.c`, 29 in `quickjs.h`,
  5 in `quickjs-atom.h`. It touches neither the interpreter, the GC, the JSON
  parser nor the modules.
- **Time.** Scanning the `.form`s and compiling with the scope moved the
  suite's times by nothing outside the noise; `bintana check tests/widgets`
  takes 0.17 s.

## The tree moved

The controls that collided were renamed so they could be refused: `Config` ->
`Cfg` (uptime), `Split` -> `Split1` (IDE and widgets), `Message` -> `TxtMessage`
(GitForm), `Grid` -> `Grid1` (invoices, sales, sheets) and `Sheet` ->
`SheetView` (ReportForm).

| moved to bare names | references |
|---|---|
| IDE, the 29 small forms | 639 |
| IDE, `MainForm` | 97 |
| `lib/` (charts, datagrid, dialog, markdown, pdfview, propertygrid, qr, report) | 157 |
| `examples/` (57 forms) | 944 |
| **total** | **1,837** |

A second pass (2026-11-28) used the compiler instead of a pattern --
`Source.FormUses` for where a bare name is the control, `Source.Check` for
which use is a write -- and moved **36 more** the first had left (IDE 23,
`lib/` 2, `examples/` 11), plus **1,813** in applications outside this
repository. Six `this.<control>` remain in production, all in comments that
explain load order (`this.TxtFind` does not exist yet when the `.form` applies
`Text`); `tests/` keeps `this.` because it exercises both spellings.

The first program migrated from outside was Bintana Draw: 108 KB of
`MainForm.js`, 98 controls, 211 instance methods. `this.<control>` went from 245
to 0 in `MainForm` and from 25 to 0 in `StencilsForm`. Its `ConfirmForm` is the
edge: its controls are only touched in `static ask`, where there is no form yet,
and stay `dialog.BtnSave`; its self-check reaches `MainForm` from outside and
still says `fm.Canvas`. The scope belongs to the class's methods, not to whoever
looks at the form from another object. The one collision was `Scroller`, a
runtime class.

## The traps it found

Each cost a run and is in the patch's comment:

1. **The hidden variable goes in the body's scope, not in `add_var`'s scope 0.**
   A nested function reaches its enclosing function's variable through
   `parent_scope_level`, which is the body's scope, and only falls back to
   `find_var` when that level is not the arguments' scope. A variable in scope 0
   was invisible: the resolver took the body for the arguments' scope and
   stopped, and the name compiled as a global read of `undefined`.
2. **`s->form_member` is read and cleared on entering
   `js_parse_function_decl2`.** The first version only read it; every nested
   function believed it was the owning method, initialised its own `<form>`
   from its own `this` -- `undefined` in a plain function -- and the bare name
   failed inside it.
3. **`new` is not a form name.** The rule survives the reserved-name refusal
   because a `new` inside a method can name a local class declared further down,
   which the parser has not seen yet.
4. **A reserved name is refused at load, not shadowed in silence.** The first
   version let the control win except after `new`; the suite disproved it with
   `Config` (uptime) and `Split` (widgets): a `Config.All()` outside a `new`
   compiled against the part. The loader now walks every name of the `.form`
   (`form_names_each`, the compiler's list too) before building and fails with the name and the file that declares it.
5. **The names check had to know about the form's file.** The project's
   `unresolved` said "write this.Label1" on a use that is now correct.

## What it does not do

- **A later declaration in the same block** (`Lbl.Text` before `const Lbl`) is
  the half the parser cannot see.
- **Destructuring** (`[Btn1] = ...`) is the edge left of the read-only rule.
- **A module's private name is reserved too**: the scan does not tell an
  exported `const` from one the file keeps. It over-restricts a control (forcing
  `this.Name`) and breaks no code.
- **A subclass of a form does not inherit its base's `.form` names**: the
  `.form` is the declaration of its own class.
- **A control added at run time** is reached with `this.`; the scope is the one
  read at load.
