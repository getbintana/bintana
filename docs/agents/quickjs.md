# QuickJS: the fork and the language

The traps and decisions of this area, each with what it cost and the rule it left. [`AGENTS.md`](../../AGENTS.md) states the rules that apply to every change; this file is the evidence behind them and the detail that only matters here.

## The patches in vendor/

`vendor/quickjs` is a **submodule** of
[`getbintana/quickjs`](https://github.com/getbintana/quickjs), branch `bintana`:
upstream **v0.19.0** plus the seventeen patches below, one commit each. The fork's
`BINTANA.md` is the recipe; what follows is what each patch does and what
dropping it costs.

**The fork's code is in its `bintana/` and not in `quickjs.c`** (patch 0, which
is the first and has no behaviour of its own). `bintana.h` has the state kept in
the engine's structs, behind one field `bta` in each, and the functions the
engine calls; an `.inc` per subject is included at the end of `quickjs.c`. What
is left there is a call of a line where the engine has to ask: 2,400 lines
became some 300. **A patch that needs to remember something adds it to the
struct behind `bta`, and never to the engine's.**

**Moving it was held to the old engine, and that found what the suites had not.**
Both compiled every `.js` of this tree, whole and cut short at random places,
and their symbols, errors, free names and stopping lines were compared: the old
one refused `delete this.rows[Btn]`, which is fine, and reported `x => x` with no
parameters. Reading it for the move found the other: `++Btn`, `(Btn) = x` and
`[Btn] = x` replaced a form's control in silence (26, below).

**A patch keeps its number, and the numbers have gaps.** There were twenty-eight
until the rebase onto v0.19.0, and the steps of one feature are one patch now,
under the lowest number: 5 holds 13; 6 holds 7, 8, 9, 10, 15 and 20; 16 holds
18; 22 holds 23 to 27. The sections here stay one per number, since each has its
own reason and its own test, and say which patch they are in. The next patch is
30.

**What v0.19.0 cost was a leak that nothing reported.** `c40c431` made a module
value a counted reference to its record, beside the one the context's list
holds, and patch 14 dropped only the list's: 320 bytes a `Source.Check`, with no
conflict, every suite green and `Modules`' 4 MB too coarse to see it. The fork's
`bintana-test.c` holds it now, and is where a check goes that a program in this
tree cannot make. **When upstream changes who owns what, read the patches that
free something.** It also took patch 12's optimisation, changed the wording of
many of the engine's errors (none that this tree matches on), seeds its hash
tables from the operating system, so `JS_NewRuntime` can answer NULL for want of
entropy as well as of memory, and copies a string slice made into a property
name.

**The GCC 14+ fix, a port of bellard/quickjs `10c81b1` (`2f0aa72` upstream),
is in v0.18.0, and the cherry-pick that carried it before the release
(`6de8b67`) is gone: the rebase dropped it, as designed.** `JS_MKVAL`
wrote only the 32-bit half of a `JSValue`'s union, and since GCC 14 (GCC PR
114134) every `js_int32`/`js_bool` inlined into `JS_CallInternal` became a
read-modify-write through the stack. On GCC 16: a 3e7-turn integer
loop went **1650 -> 580 ms** and 2e7 property reads **1092 -> 570 ms**, Release
against Release. **The release builds were `-O0` too**: an unset
`CMAKE_BUILD_TYPE` is `Debug` here, and the `package` and `windows` jobs set
none, so the tarball and the zip ran four times slower than the same source
optimised -- `RelWithDebInfo` in both now, as `docs/installing.md` says.

**The runtime never throws an `InternalError`, because upstream made that
class uncatchable from JavaScript** (`db0fe52`, in v0.18.0) -- it means the
engine is in a state nobody should carry on from. The runtime used to throw one
122 times, for ordinary failures a program is documented to catch (`File.Load`'s
*cannot read*, Http, Zip, Sqlite, Media), so on that engine every `try {
File.Load } catch` would have stopped catching with nothing failing to build.
Every one is `JS_ThrowPlainError` now: each was read, and none was a wrong
argument that wanted a `TypeError`. `tests/api` fails on a
`JS_ThrowInternalError` anywhere under `runtime/src`, naming the line, and
`tests/widgets`' `File` asserts a failed `File.Load` is caught as an `Error`
(red on the old spelling). A new throw is `JS_ThrowPlainError`, or a
`TypeError`/`RangeError` when that is what the refusal is. The rebase onto
v0.18.0 took the two changes it brought: `JSInterruptHandler` now
takes a `JSContext*` (`876442b`, `task_interrupt` in `bta_task.c`), and an
untagged template literal compiles to `OP_add` (`c359cac`), which is the path
patch 1 hooks -- `testDecimal`'s template assertions are the ones to read.

**v0.18.0 reverted the computed-property evaluation-order block, and patch 10's
hunk sits exactly on it.** `0db3949` implements the spec change (ToPropertyKey
after the right-hand side) by removing `e995085`'s block from
`js_parse_assign_expr2`; patch 10's diff carries the old block as context, so a
resolution that takes "both sides" puts it back. Nothing fails to build. The
engine's bytecode verifier then refuses the prelude -- `qjs -C
runtime/js/rad.js` answers `InternalError: stack underflow (op=17, pc=0)`,
`op=17` being `dup` at pc 0 -- and Bintana prints it twice (rad.js and forms.js)
and comes up with `GLOBAL`, `File.LoadJson` and `Settings` undefined. Keep only
the Bintana block, and run the same check on `forms.js`: it names the file in
one line and costs nothing.

**`JS_NewContextRaw` now unlinks a context whose `class_proto` allocation
fails** (`8e14a39`), and that is the function `bta_new_context` calls. Before
the fix its `if (!ctx) return NULL` returned with the context still on the
runtime's GC list, so the next `JS_FreeRuntime` walked freed memory -- the
check was there and was not the whole answer. `bta_app_new` and `bta_task` now
check `JS_NewRuntime` and `bta_new_context` and say out of memory instead of
dereferencing the failure.

**A stale `origin/bintana` in the submodule looks exactly like a diverged pin,
and it is not one.** Working on the seventh patch, `vendor/quickjs` sat detached
at a commit whose history had the same seven subjects as `origin/bintana` and
whose trees differed by one hunk -- the `free` a value `JS_DebugSetLocal` returns
early without, on a frame with no locals, which is the `JS_FreeRuntime` abort
patch 4's own note records. That reads as **"the published branch lost a fix"**,
which is what I concluded, wrote into this file, and put in a commit message.

It had not. The fork checkout has its own `.git`, its `origin/bintana` was
already the pinned commit, and nothing was missing anywhere: the submodule's
remote-tracking ref simply had never been fetched since the push. **A
remote-tracking ref is a cached belief about a remote, and the only way to know
is to fetch** -- so

```sh
git -C vendor/quickjs fetch && git -C vendor/quickjs log --oneline origin/bintana..HEAD
```

before concluding anything from `git branch -vv` in a submodule. Two clones of
one repository, one of which is a **working directory of the application rather
than the fork itself**: the fix was where it had always been.

**And a false finding in a commit message is worse than none**, because this
file then repeats it: both were corrected in the amend, and the hunk is what
made me look for the fork checkout at all -- which is where the actual work
belongs. **The patch goes in a checkout of the fork**, on the `bintana` branch,
and the submodule moves to the commit that comes out of it.

An upgrade happens in two repositories:

```sh
# in a checkout of the fork
git fetch upstream --tags && git rebase --onto <new tag> v0.19.0 bintana   # resolve, build
git push --force-with-lease origin bintana

# in this tree
git submodule update --remote vendor/quickjs              # and commit the pin
```

Then the suite. All are marked `Bintana patch` and their number in the source, and
**dropping one does not fail to build** -- that is the property they share and
the reason `tests/widgets` asserts each of them: `Decimal` (1), `JsonFiles` (2),
`strictChecks` (3), `testDebugger` (4), `testCuratedLanguage` (5, 6 and 28),
`refs` (6's fields), `LongAppend` (11), `StringSearch` (12), `Modules` and
`Imports` (6's exports, 14, 16, 17 and 29), `ReferenceHint` (19), `NotAFunction` (21),
`FormScope` and `DebuggerForm` (22). What a program cannot ask is in the fork's
`bintana-test.c`. Grep the fork for the marker after a rebase; there is no
build-time check that they survived.

### 1. Operators on a Decimal

`quickjs.h` gains `JS_SetArithHandler`, and four of the arithmetic slow paths in
`quickjs.c` -- `js_add_slow`, `js_binary_arith_slow`, `js_unary_arith_slow`,
`js_relational_slow` -- consult it **before** they reach `ToPrimitive`. One
helper, `bta_arith`, maps the interpreter's opcode to a public enum so an
embedder never depends on the opcode numbering.

It is what makes `precio * cantidad + iva` exact
(`runtime/src/bta_decimal.c`), where a value is an exact **fraction** rather than
a scaled integer -- the scaled version could not make `(10 / 3) * 3` be ten, and
that is the assertion to run first if this ever looks broken. quickjs-ng removed the operator overloading and
the `BigDecimal` that Bellard's quickjs carried, so without this the only decimal
possible is `a.Plus(b)` -- which for the audience this language is written for is
not a decimal at all. **Dropping the patch does not fail to build**: the handler
is never called, every operator on a `Decimal` silently falls through to
`ToPrimitive`, and arithmetic answers with doubles again. `tests/widgets`
asserts it (`Decimal`), including that nothing *else* changed -- a patch to the
interpreter's arithmetic is where a language breaks quietly.
### 2. JSON numbers and the decimal comma

`json_parse_number` used `strtod`, which reads the C locale's decimal separator:
`json_parse_number` used `strtod`, which reads the C locale's decimal separator.
The runtime calls `setlocale(LC_ALL, "")` at startup and so does GTK, so on any
desktop that writes a
decimal comma -- es, de, fr, pt, ru -- **`JSON.parse("0.05")` answered 0**, and
silently: a `.form` carrying `Step: 0.05` loaded a spin that would not step, a
rate in a settings file came back whole, and nothing said so. It is fixed by
calling `js_atod`, which is QuickJS's own conversion and what every other number
path in that file already uses.

`tests/widgets` asserts it (`JsonFiles`), and that assertion only means anything
in a locale with a comma -- which is the machine this is developed on, and not
CI's. Check it after any QuickJS upgrade.
### 3. Which property was refused

Three sites that refuse an addition to a non-extensible object threw *"object is
not extensible"*, and the atom was in hand at every one of them. They name it
now: **`no 'Txt' to assign: the object is not extensible`**. Two lines of helper
and three call sites, the same shape `JS_ThrowTypeErrorReadOnly` two lines above
has always had.

It matters because of `bintana --strict`, where a control is made
non-extensible so a misspelt property throws where it is written
(`docs/notes/strict-checks.md`). The point of that mode is to be told *which* name the
class does not have, and without this it says only that something was refused --
which, on a line that assigns three properties in a row, is the wrong half of the
answer.

**Dropping this patch does not fail to build**, and nothing stops working: the
refusal is still a refusal. The message goes back to the vague one, and
`tests/widgets` says so (`strictChecks` asserts `no 'Txt' to assign`).
### 4. The debugger

`quickjs.h` gains `JS_SetDebugHandler`, `JS_DebugStopOnThrow` and six readers --
`JS_DebugPosition`, `JS_DebugBacktrace`, `JS_DebugLocals`, `JS_DebugLines`,
`JS_DebugEval` and `JS_DebugSetLocal` -- and `JSStackFrame` gains two fields. Everything that *decides* anything is in
`runtime/src/bta_debug.c`; the vendor only exposes what its own frames already
hold. `docs/plans/debug-plan.md` is the design and the measurements.
- **The hook is reached through a second dispatch table**, not a branch
  (2026-10-29). With computed goto, `JS_CallInternal` picks
  `dispatch_table` or `debug_table` once at entry from `rt->debug_handler`;
  every entry of `debug_table` is the trampoline `case_debug_step`, which calls
  the handler with `pc - 1` and jumps where `dispatch_table` would have. The
  `switch` spelling keeps the old branch. **What it rests on**: the handler is
  installed before any code runs and never removed, so a frame cannot need the
  other table halfway -- an *attach* would break that, and the comment beside
  the macro says where the table would then be re-read. Dropping it does not
  fail to build and fails no test: what it changes is a clock (the ordinary
  road 9-13 % faster), and the record is the table in
  `docs/plans/interpreter-plan.md`, stage 1. Before it, the hook was a branch
  in both spellings of `SWITCH`, measured at **+12.5 % / +16.4 %** before the
  GCC fix and **0 % / about 10 %** after (arithmetic / property reads).
- **The handler is called once per line, not per opcode**. The frame keeps `bta.pc_lo`/`bta.pc_hi`, the pcs of the line
  `bta.line` was read from -- the whole run of pc2line entries on it, since
  QuickJS writes one per expression for the column -- and `case_debug_step`
  compares the pc with them and calls the handler only outside;
  `bta_line_range` answers the line and its range then, by a binary search of
  a table of runs kept on the `JSFunctionBytecode` (`bta.lines`, decoded from
  pc2line the first time a debugger asks, freed with the function, NULL with
  no debugger). Per opcode the handler had decoded from the start of the
  function, which with the IDE attached and nothing armed made a loop 30 times
  slower; the numbers are in `docs/plans/debug-plan.md`, *What the debugger
  costs while it is attached*. **What it rests on**: inside the range,
  `JS_DebugPosition` would only have answered "the same line", which
  `on_step` returns on before it does anything else -- so a new early return
  in `on_step` that comes *before* the position (a stop that wants every
  opcode) would need the trampoline to call it again. Dropping any of the
  three fails no test: the debugger's tests pass on all, slower.
- **The frame's `bta.this_obj`** exists because `this` is a *parameter* of the call
  and had no slot on the frame: a debugger could read every local of a method
  and not the one name its body uses most. Borrowed like `cur_func` -- the
  caller holds it for the length of the call -- so it is neither duplicated nor
  marked. **A generator's frame is not built by the call that runs it** but in
  `async_func_init`, and until v0.19.0's rebase nothing set the field there: the
  values panel read uninitialised memory for `this` in a `function*`.
- **The frame's `bta.line`** is the line that frame was last reported at.
  One line is many opcodes, so something has to say when the program *left* it,
  and a single global "last line" cannot: returning from a call lands back on
  the line that made it, which stopped twice. The memory belongs to the frame
  because the question does.
- **A line with no pc2line entry of its own cannot stop.** QuickJS emits an
  entry where the line *changes*, so two statements it runs together share one:
  `let total = 0;` right under `function Main() {` has none. A breakpoint there
  would arm and never fire, silently. `JS_DebugLines` is what lets
  `bta_debug.c` move it to the next line that exists and tell the IDE where it
  went -- which is why a file is compiled and run in two steps. (It used to be
  one step without `--debug`; it is always two now, because whether a file is a
  script or a module is decided by compiling it -- see *A file with `export` is
  a module* -- and the compile is then the one that runs.)
- **A direct eval cannot read a frame, and that is not a bug to work around.**
  It is the eval that sees an enclosing scope, and QuickJS compiles one against
  a lexical scope index the *compiler* wrote into each `OP_eval`; there is no
  such number for an arbitrary pc, so with none of them arguments and `var`s are
  in scope and a `let` is not. `JS_DebugEval` wraps the expression in a function
  of the frame's own names and calls it with the frame's own values instead,
  which also buys the property worth having: **what an immediate window can name
  is exactly what the values panel shows.**
  **But not every name of a frame is a name a parameter list takes** (2026-11-25):
  a derived class's method keeps `this` in a local of that name, and the own
  names went into the list unfiltered -- `function(a, this)`, *SyntaxError:
  missing formal parameter* for every expression asked in every method of every
  `extends` class, which is every handler of every form. `bta_plain_name` is the one check, for the panel
  and the box and for own names and outer ones, and `bta_frame_this` the one
  answer for `this`: the frame's, or that local, or an arrow's captured one,
  which made `this.v` in an arrow `NaN`. The panel used to list the local and
  the frame's `this` as two rows. `testDebuggerThisEval` asks in both.
  The suite had asked only in plain functions and in a derived class's
  *locals*, never an `eval` in one.
- **Frame 0 is the topmost frame running *code*.** A throw is reported from
  inside `Error`'s own constructor -- a native frame with no line and no locals
  -- so the numbering skips native frames *at the top*, in one place
  (`bta_frame_first`), and `frame: 1` means the same frame to the backtrace, to
  `locals` and to `eval`. A native frame *between* two JavaScript ones is a real
  part of the stack and is reported as `(native)`.
- **Stopping on a throw is every throw.** Whether something above will catch it
  is not a question the engine can answer when it is raised. The hook is in
  `build_backtrace`, after `in_build_stack_trace` is back down so the handler
  can build one of its own, and it is told apart from the per-opcode call by a
  **NULL pc** -- one handler, because two would be two places to keep in step.
- **The debugger must not stop inside its own expression.** A watch, a condition
  or an immediate runs JavaScript while the program is held; without a flag the
  hook fires inside it and the debugger stops in itself, with the program's
  stack underneath. `dbg.evaluating` is that flag and every entry point sets it.
- **An audit found four ways the channel ended the program wrongly, and each is
  now a rule.** *The IDE going away* set RUN and left every breakpoint and
  stop-on-throw armed, so the next breakpoint said so down a closed pipe and
  SIGPIPE killed the program (exit -13, the code after it never run):
  `detach()` disarms everything on end of input or `EPIPE`, and SIGPIPE is
  **blocked around the write** and taken off the queue with `sigtimedwait`
  rather than ignored, because an ignored signal is inherited by every child
  `Exec` starts. *The debugger's own JavaScript* -- `JS_ParseJSON` of an order,
  the getters `locals` renders -- stopped the program inside the debugger when
  stop-on-throw was on: every order runs under `evaluating`
  (`obey_as_debugger`). *`JS_DebugSetLocal`* returned early on a frame with no
  locals without freeing the value, and `JS_FreeRuntime` aborted (134) -- the
  vendor patch now frees it on every road. *Two orders in one write* went into
  stdio's buffer while `poll` watched the descriptor, and the second waited
  forever: stdin is unbuffered under `--debug`. Two more from the same audit:
  an order past **8 KB** was split by a fixed `fgets` buffer into two fragments
  that each failed to parse, so a long `eval` never answered -- `read_order`
  reads a whole line into a `GString`; and a breakpoint matched the file by a
  **bare suffix**, so one on `Form1.js` stopped in `MyForm1.js` (and an empty
  name in every file) -- `path_is` wants the tail to start at a separator. `testDebuggerOrders` is red on
  the old binary for the second and third; the SIGPIPE half needs the channel
  closed from outside and was measured with a Python driver.
- **A module is a record and not a function, and the readers had to learn
  both halves of that.** `JS_DebugLines` answered nothing for a module (its
  `bta_lines_of` returned on `JS_TAG_MODULE`), so a breakpoint in a module file
  had no line to arm on; it reads the record's `func_obj`, the module body's
  bytecode, now. And **a module's private top-level names are closure variables
  of every function that uses them** -- `const K` in a module, read by
  `twice`, lives in `twice`'s `var_refs` and not in its frame -- so the values
  panel did not show it and `eval` of `n + K` was `ReferenceError`.
  `JS_DebugLocals` and `JS_DebugEval` read `closure_var` through the function
  object's `var_refs` (`bta_closure_slot`) after the frame's own names (an own name hides an outer
  one, as in the code), skipping what a parameter list cannot take (an arrow's
  `this`, `new.target`, the engine's `<...>`). The row carries `Closure: true`.
  The same was always true of a variable a nested function captures from an
  enclosing one; a module made it the common case. `tests/widgets`'
  `modulesDebugger` stops in a module and reads `K` both ways.
- **Dropping this patch does not fail to build.** The handler is never called,
  `--debug` waits for a debugger that can never stop anything, and the IDE's
  Debug menu does nothing at all. `tests/widgets` asserts it (`testDebugger`):
  it runs a real program under `--debug` through `Exec`'s `Control` and `Write`,
  and *the debugger stopped it once* is zero without the hook. `tests/ide`'s
  `debug` phase covers the IDE's half -- the commands, and the gutter mark being
  the state -- and deliberately starts no child, because driving one from there
  says the same thing again, slower and through a window.
- **Three more verbs arrived later, and two of them were already half there.**
  Conditions had been built in the runtime for as long as they existed and had no
  way in from the IDE: `Debugger.armCommand` sent `{do,file,line,id}` and never
  `when`. The way in is one dialog (`BreakpointForm`) for the condition and the
  **logpoint**'s message, and the trap it carries is that **a setting changed on
  a running program is a fresh breakpoint** -- the protocol has no *change a
  breakpoint*, so it is a `clear` by the id that is armed and a new `break`.
  A logpoint is `log` on the same order: the expression is evaluated where the
  program stands, sent as `{"event":"log",…}` and **the program is not stopped**,
  which is why a loop records every turn and holds none. Because a log line is a
  sentence and not a value, `evaluate` gained a `message` mode that hands a
  string back unquoted, where the immediate box and the values panel quote one --
  and the string is unwrapped by the evaluator rather than by `say_log`, so there
  is one place that knows how a result becomes text.
  **`runto` is a one-shot breakpoint**: armed like any other, removed from
  `dbg.breaks` the moment it is reached, so a loop under it stops once; a second
  `runto` drops the first, and it is not announced with `armed` because there is
  no mark for the IDE to move. It appears in `obey` with the other verbs and is
  ignored by an older runtime, which is the whole point of *a verb appears when
  it works* -- and the comment at the end of `obey` had been listing `runto`,
  `eval` and `stopOnThrow` as not built long after two of them were, which is how
  a reader concludes a verb is missing.
  `tests/widgets` holds the protocol (`testDebuggerRunTo`, `testDebuggerLog`) and
  `tests/ide`'s `debug` phase holds the IDE's half: the dialog, the tooltip that
  says both settings, the arm command carrying them, and the refusal of run to
  cursor with nothing running.
### 5. `async` is refused where it is written

Two guards in `js_parse_function_decl2` (`quickjs.c`) turn every spelling of
`async` into a `SyntaxError` on the word itself. Two, because `func_kind`
arrives two ways: a method or an arrow is called with it already set, a
declaration or an expression has it upgraded from the keyword a few lines in.
Both are one `if`.

**What it replaced is the reason it exists, and it is not obvious.** Not
installing `JS_AddIntrinsicPromise` was a decision about the language and a good
one -- but that intrinsic is also **the only thing that registers the engine's
ten async classes**, `JS_CLASS_ASYNC_FUNCTION` among them. An unregistered
class has a NULL finalizer and a NULL mark function, so the object `js_closure`
built for an `async` function never released its bytecode and was never
collected, and `JS_FreeRuntime`'s `assert(list_empty(&rt->gc_obj_list))` aborted
the process at exit -- **after** the program had done its work and called
`Application.Quit(0)`, with an exit status of 134. A build with `NDEBUG` leaked
it in silence instead. It cost nothing for years because nothing in this tree
writes `async`; the day an application did, it would have looked like a bug in
the runtime's teardown and not in a word the manual said was unavailable.

**The intrinsic is installed now, and the decision about the language is
not reversed**: modules need it (a module is evaluated through a promise), so
`bta_new_context` installs it and `bta_close_hatches` deletes the `Promise`
name. What that changes here is only the failure: an async object would now be
collected. The guard stays, because the language still has no promise to give
an async function -- and with the classes registered, `import()` and a module's
top-level `await` went from aborting to working, which is why patch 13 refuses
them beside this one.

The bisection that found it is worth keeping: an async function **inside a
function that is never called** is clean, which rules out the parser and the
bytecode and names the culprit as *creating the object*. That is why the guard
is in the parser rather than in `js_closure` -- the refusal belongs where the
word is, so `Source.Check` sees it and an editor can underline it.

**Dropping this patch does not fail to build**, and nothing stops working until
somebody writes the word. `tests/widgets` asserts it
(`testCuratedLanguage`): seven spellings -- declaration, expression, arrow,
class method, object method, async generator, and one that awaits -- each
refused with a message and a column.
### 6. The parser reports what it declared

`quickjs.h` gains `JS_SetSymbolHandler` and `JSSymbolKind`, and the parser calls
the handler -- installed for one compile and taken out after it -- from
`js_parse_class` (the class at its name, each method at its own), from
`js_parse_function_decl2` (a top-level `function`), and from `set_object_name`
and `js_parse_assign_expr2` (an anonymous class expression, named by the
assignment that wraps it). It is what `Source.Symbols` is: classes, methods
and top-level functions with their line, so an editor does not have to guess
with a pattern.

**The four patterns it retired are the argument.** `FormFiles.hasHandler`,
`openHandler`, `handlersIn` and `Navigator.SYMBOL` each answered *what does this
file declare* differently: one anchored at four spaces, one matched a mention in
a call, all of them found a method in a comment, and the IDE marked handlers as
written and jumped to calls because of it. A parser knows what a comment and a
string are, and there is one of it. It is also faster: **3.4 ms against 5.1 and
6.9 ms**, measured on the IDE's own 110 KB `MainForm.js`.

**Three things about the patch itself are load-bearing.** The handler lives on
the runtime and is installed around a single `JS_Eval(COMPILE_ONLY)` rather than
gated by a flag, because what an embedder wants is one compile's answer and a
handler that stayed would report `rad.js` and every `.form`; a syntax error
still reports what was collected, because half a file is the ordinary state of
one somebody is typing in; and an anonymous class expression is reported *after*
its methods, since its name only exists once the assignment around it is parsed
-- the one case where the order is not source order.

**Dropping this patch does not fail to build.** `Source.Symbols` compiles
and answers `[]` for every source, so the IDE's outline, its handler marks and
its go-to-symbol all go empty together -- with the suite red in `tests/widgets`
(`testCuratedLanguage` asserts the classes, methods and lines) and in `tests/ide`
(`goto` asserts a method typed and not saved is still found).
### 7. The parser reports a class's base class

*In patch 6.*

`JSSymbolHandler` gains a `supertype`, which is the name in an `extends` clause.

**It is the smallest change in this list and the one that was missing for
longer than it looks like it is.** The sixth patch answers *what a file
declares*: a class, its methods, the class a method is in. It does not answer
*what a class has*, and the difference is everything above the class's own
body — `Widget` alone is 66 names, so an editor asking about a library class
was being offered **2 of the 68** it has. Nothing could be done about it in the
IDE: a class in a file the IDE never runs is a lexical binding with no class
behind it, so the runtime's own lookup refuses it too, and **the missing thing
was a class, not a lookup.**

**Three things are load-bearing, and the first is a wrong answer the first
version gave.** The heritage is parsed *after* the class is named, so the report
cannot happen where it did:
- **A class with an `extends` is reported after the heritage is read**, and one
  with none is reported exactly where it was. The property the early report
  existed for — *a half-typed file still lists what it declared* — is kept by a
  third report in the `fail` path, with no supertype, since the heritage is
  either what failed or what was never reached.
- **A `supertype` is captured as a bare identifier and then checked against the
  opcode the heritage compiled to.** `extends mixin(Base)` and
  `extends Base.field` both *start* with an identifier, and trusting the token
  reported `mixin` as the base class — a wrong answer where the comment
  promised none, and the reason the header says "a bare identifier". Four
  opcodes are a name and nothing done to it (`OP_scope_get_var`, `OP_get_var`,
  `OP_get_loc`, `OP_get_loc_check`); everything else reports nothing. No
  lookahead, no backtracking, no reading the bytecode back for a name.
- **Every one of the 207 classes in this tree extends a bare identifier** —
  `Form` 125, `Record` 45, `Component` 30, and six more. That is what makes the
  limit cost nothing here, and it is a measurement rather than an assumption:
  `grep -rhoE "class \w+ extends [\w.]+" --include="*.js"` over `ide/ lib/
  examples/ tests/ runtime/js/`.

**Dropping this patch does not fail to build** and nothing stops working: the
symbol report is the sixth patch's, unchanged in everything but one more
argument. `tests/widgets` asserts it (`testCuratedLanguage`: a class that
extends one, a chain, one that extends nothing, an `extends` that is a call, a
method, and **a class that breaks in its body still carrying the supertype it
read before the break**), and without it the editor's completion of a library
class is the 2 of 68 again.
### 8. The parser reports a member's parameters, and its kind

*In patch 6.*

`JS_SYMBOL_STATIC` / `_GETTER` / `_SETTER` beside `JS_SYMBOL_METHOD`, and a
`params` on every method, in the spelling a declaration uses: `[name]`
optional, `...name` a rest.

**The two arrived in one commit, and the plan said two.** The seventh was going
to be `static`-versus-accessor alone and separable; the parameters are the
parameter loop in `js_parse_function_decl2`, and the kind is only known at the
call site — **so reporting the parameters moves the report, and a moved report
sees the kind for nothing.** Two patches would have been one patch and one
patch that had to wait for the other.

**The parameters are the one answer a host cannot get elsewhere**, and that is
what the seventh patch's author had already worked out from the other side:
ECMAScript discards a parameter's name at parse time, so the function object
keeps the count and not the names, and `Function.length` is a *lower bound* the
moment one parameter has a default. A class in a file the host never runs has
neither. The loop is the last place the information exists — `Make(a, b)` and
`WithOpts(a, b = 1)` and `WithRest(a, ...rest)` all read out of it.

**And a `static` and an accessor were the same answer to three questions.** All
three reach `js_parse_class` as a method of the same name, so
`Source.Symbols` reported `static Make()`, `get Value()` and `turn()`
identically — and the test said `Make` was a `Method`, which is how a
limitation ends up written down as an expectation. `Chart.Refresh` and
`Widget.New` are properties of their class and not of an instance; a `get X` is
a property. The difference is `Value: T` against `Value(): T`.

**Three bugs the shape of it produced, all in the first version.** The buffer
was zeroed *inside* the parameter loop, so only the last parameter of a method
with more than one survived — `Make(a, b)` reported `b`. A rest was marked
optional on top of being a rest, and `...rest` came out `[...rest]`, a rest that
takes nothing. And the parentheses went on nowhere for the first attempt, so the
host received `a` where it expected `(a)`: **the parentheses are added by the
reporter and not by the loop**, which is what makes one spelling for the parser's
answer and for a class's own `Signatures`.

**And a fourth, which every test passed and generated output shipped.** The buffer lived on `JSParseState` -- one for the whole parse -- and
a method is reported *after* its body, so any nested function with a
parenthesised list overwrote it: `Ask(message, options)` with a
`map((x, y, z) => x)` inside reported `(x,y,z)`, and a top-level function,
reported *before* its own loop, carried the previous function's list.
The declaration generator of the time (since removed) wrote
`QrCode.Encode(value, n)` for `Encode(text, opts)` and `Table.Where(row)` for
`Where(sql, ...params)`, and `api.sh` was green, because the generator and the
check read the same parser -- **an oracle that shares its
source with the thing it checks agrees with it, bugs included.** The list is a
field of `JSFunctionDef` now (a nested function has its own `fd`), the function
report comes right after the loop (and in the `fail` path, so a half-typed list
still lists the function), and `testCuratedLanguage` holds every nested shape:
an arrow in the body, a function in a getter, an arrow in a default, two
top-level functions in a row. The same commit gave a `static get`/`set` kinds of
its own (`StaticGetter`/`StaticSetter`) -- it was reported as an instance
getter.

**`[name]` is a parameter with a default of its own** (a later commit,
2026-12-01). It was every parameter after the first that had one -- where
`Function.length` stops -- so `Probe(options = undefined, callback)` reported
`([options], [callback])`, and `api.json` and completion offered to leave out a
callback that is required. Seven of the HTTP part's verbs read
`(url, [options], [onDone], [onError])` the same way. A rest is still
`...name`, and a destructuring parameter follows the same rule (`a`, or `[a]`
with a default), reported once its initializer has been read. It kept the old
rule until the rebase onto v0.19.0, and a destructuring rest came out `...[a]`.
`testCuratedLanguage` holds the names, the fork's `bintana-test.c` the rest.

**Dropping it does not fail to build** either, and the fallback is the seventh
patch's answer with no kinds: a member's name and nothing else. `tests/widgets`
asserts it in `testCuratedLanguage` (the three kinds, and the parameters of a
plain, an accessor and a static), and `tests/ide` asserts that a library class's
method says its parameter *names* — which is the half no runtime verb could
reach.
### 9. The parser reports every scope and every declared variable

*In patch 6.*

`JS_SYMBOL_VARIABLE` and `JS_SYMBOL_SCOPE`, and the handler gains an
`end_line`. It is what lets the IDE offer, for a bare name, the parameters and
locals in scope at the cursor rather than every word in the buffer.

**The variable is reported in `js_define_var` and nowhere else**, because all
four declaration paths go through it -- `js_parse_var`, the `for...of` head and
both destructuring branches -- and a `catch` binding does too; four call sites
would have been four places to forget one. The name has been read by then, so
the line is `last_line_num`. **The scope is reported at `done:`**, for every
function the parser finishes -- an arrow and a function expression as much as a
method -- with `last_line_num` as its end, and in the `fail` path with the
current token's line: a function that broke is a scope up to where it broke,
which is the line somebody is typing on. A scope may be anonymous, which is the
one kind `bta_report` lets through with no name.

**Every existing consumer filters by `Kind`**, and the ones that did not --
`tests/widgets`' `named()`, and a count of what broken source reached -- were
asserting over *every* symbol and broke on the first run; they ask for
declarations now. Anything new that reads `Source.Symbols` whole wants the
same filter.

**Dropping it does not fail to build**: the report is the eighth patch's with
two kinds fewer, and the IDE's bare names go back to the globals alone.
`tests/widgets` asserts it (`testCuratedLanguage`: each declared name at its
line, a scope with its parameters and span, an arrow, and one that broke) and
`tests/ide`'s `completion` asserts what the IDE makes of it.
### 10. The parser reports each declaration's JSDoc comment

*In patch 6.*

The handler gains a `doc`, and there is one more kind, `JS_SYMBOL_ASSIGNED`.
It is what makes a member written in JavaScript document itself the way a
native one does beside its C entry (see *what a member is for is written once*).

**The lexer keeps the last comment that opens with two stars**, as a span of
the source and the line it ended on, and a declaration takes it
(`bta_take_doc`) only when it is adjacent (`bta_look_doc`): ending on the
line before or on the same line, with nothing between it and the token but an
identifier, a dot, an `=`, a `*` or whitespace. Without the adjacency the first
version documented a plain method with the last `/** … */` written inside the
body of the one above it. A class's comment is taken at its line, a member's at
its line, a top-level function's before its parameters -- and an anonymous
class's is held until the assignment that names it reports it.

**`JS_SYMBOL_ASSIGNED` is a function assigned at the top level, named by its
target as written**: `File.LoadJson`, `Widget.prototype.Dump`. The
assignment's left side and its documentation are *looked at* before the right
side is parsed and taken only if what was parsed made a closure
(`OP_fclosure`/`OP_set_name`), because by the time a function on the right is
read the last comment is one inside its body. **An object literal on the right
reports each function it holds** as assigned to `<target>.<name>` --
`GLOBAL.Settings.Get` -- through `bta_literal_owner`, which the literal takes so a
literal nested inside it owns nothing; a getter is reported with no
parameters and a setter not at all, since it is the same name. The host reads
the target's segment before the member as the owner, and `prototype` before
that as *an instance member*, so whatever the target was reached through does
not matter.

**Dropping it does not fail to build**: every `Doc` is empty, `tests/api.sh`
reports every JavaScript member as undocumented and `tools/docs.sh` stops
writing their rows. `tests/widgets` asserts it (a class, a method with tags, a
comment inside a body documenting nothing, an assigned function with an inline
`@returns`, a literal's method and getter, a nested literal owning nothing, and
the same through `Widget.Members` with `Sources`), and `tests/ide`'s
`completion` asserts a library member's popup row.
### 11. A long append stays linear

`js_rope_push` in `quickjs.c`, called from `JS_ConcatString` when a rope's
open leaf is full: the closed leaf joins the subtree on its left while the two
are the same depth, and the join carries leftwards -- a binary counter. It is
the one patch that is about speed and nothing else, and like 2 and 3 it is a
candidate to send upstream.

**What it replaced was quadratic, and `tests/bench` is what said so.** QuickJS
concatenates through ropes: a short append is copied into the rope's last leaf
until that leaf passes `JS_STRING_ROPE_SHORT_LEN` (512), and then the full leaf
was hung under a **new root, one level deeper**. At `JS_STRING_ROPE_MAX_DEPTH`
(60) the rope is rebalanced, which walks and rebuilds every leaf -- and a
rebalanced rope of a few hundred thousand leaves is already ~26 deep, so the
next rebalance came after another ~34 leaves (17 KB). Measured, appending four
characters at a time: 1e6, 2e6, 4e6 and 8e6 appends took **88, 218, 652 and
2731 ms**; with the threshold raised to 1000 as a diagnosis, 66, 131, 260 and
521. With the patch the rope left of the open leaf is a chain of perfect
subtrees of decreasing depth, about **2 log2(leaves) deep -- 42 at the longest
string the engine allows** -- so the rebalance is never reached: 75, 132, 259,
523 ms. Gambas's `string2` (26 million appends, 104 MB) went **34.8 -> 3.9 s**;
nothing else in the bench moved.

Three things about the shape of it. **A shared rope is never written to**: the
push takes new nodes and duplicates the children it keeps, so a copy someone
held is untouched, which the fork's test checks by appending ropes kept from
earlier. **Only a closed leaf is pushed**: a short append still goes into the
open leaf, or every four-character piece would become a leaf of its own. And
**raising the threshold is not the fix** -- it divides the quadratic term by
sixteen and keeps it.

The fork carries `tests/test_rope_append.js` (40 seeds of appends, prepends and
shared ropes against the same parts joined, plus the linearity); it was clean
under AddressSanitizer with gcc and with clang -- an ASan build routes every
block through `malloc` (`JS_ARENA_LARGE_BLOCKS_ONLY`), so the rope nodes *are*
seen there, unlike the arena note below -- and with `JS_DUMP_LEAKS`. **Dropping
it does not fail to build**: `tests/widgets`' `LongAppend` asserts twice the
appends take less than three times as long, which was 4.45 on the old engine.
### 12. A string search is the C library's

*Upstream's since v0.19.0 (`d4187c7`), which took the same change; what the patch
still carries is its test. The reasons are kept because the assertion here is.*

`string_cmp` compares two narrow (8-bit) strings with `memcmp`,
`string_indexof_char` finds a byte with `memchr`, and
`String.prototype.indexOf` (forwards) and `includes` go through
`string_indexof`. Like 11 it is about speed alone and a candidate to send
upstream.

**`indexOf` and `includes` did not even use the engine's own search.** They
compared the needle at every position through `string_cmp`, which reads one
character at a time with `string_get`; `string_indexof` -- what `replace`,
`replaceAll` and `split` use -- at least skipped to the next occurrence of the
first character, a byte at a time. So a search that finds nothing walked the
whole string at about 1.7 ns a byte: `indexOf` of an absent needle over 4 MB,
200 times, was **1343 ms, and 16 ms with the patch**; Gambas's `string1` (a
string growing to 540 KB and `replaceAll`'d 33,768 times) went **10.3 -> 5.5
s**. What is left there is copying -- linearising the rope the `+=` made and
building the result -- which `memcpy` already does.

**The answers are the fork's test and the speed is this tree's.** The fork
carries `tests/test_string_search.js`: seven searches held to ones written out
in JavaScript, 4000 random cases over narrow and wide alphabets, empty needles
and positions past either end, watched to fail on a deliberately wrong
reference. `tests/widgets`' `StringSearch` asserts the speed without a clock:
a **wide** string keeps the loops, so the same search over the same length
narrow and wide is a ratio of the machine with itself -- 1.0 on the old engine
(167 against 167 ms), 30 to 50 with the patch -- and the check is four.
**Dropping it does not fail to build**, and that ratio is what goes red.
`lastIndexOf`, `startsWith` and `endsWith` still compare position by position,
through the `memcmp` now; a backwards search has no `memrchr` the C standard
promises, and the other two compare at one position only.
### 13. `await` and `import()` are refused where they are written

*In patch 5.*

`bta_refuse_await`, asked wherever the parser accepts an
`await` -- the expression, `for await`, and `await using` in a statement, a
`for` head and a `for...of` head -- and a guard in the `import` case of the
primary expression that refuses `import(` while the token is still `import`, so
the column names the word. **The fifth patch's other half**, and written for
`docs/plans/modules-plan.md`, whose evidence it is:
- **`import()` compiled, and a program that called it aborted at exit (134)**,
  audit D1: it builds a promise, the runtime registers no async classes, and
  the object is never collected -- patch 5's mechanism by the one door patch 5
  did not guard. **And registering the classes does not make it safe**: the
  modules plan installs `JS_AddIntrinsicPromise` (a module is evaluated through
  a promise), and measured with it, `import()` runs and hands the program a
  promise whose `constructor` is the `Promise` the global deletion took away.
- **A module's top level is the only `await` left.** With patch 5 refusing every
  async function, the one function whose kind is still `JS_FUNC_ASYNC` is a
  module's body, so the guard asks `func_kind` and meets nothing else -- `await`
  stays an ordinary name in a script (`const await = 1` compiles), and inside a
  non-async function it is still the engine's own *unexpected 'await'*. Measured
  in a module with the intrinsic in: `export const x = await 41;` evaluated,
  drained by the job queue and exited 0, which is the language growing a
  promise it does not have.
- **`js_parse_for_in_of` reads `await using` on its own**, without asking the
  function's kind -- the first version guarded the four places that ask and
  `for (await using r of [])` still compiled. A probe that compiles every
  spelling as a module is what found it; the `await` paths are five and not
  four.

**Dropping it does not fail to build**: `import()` compiles again and aborts at
exit, and a module may await. `JS_DetectModule` tells a module whose parse stopped
at one of these refusals from a script: it asks the script parser, and a module
fails on its `import`/`export` syntax, parses as a script, or refuses the word
again. Without it `run-test262` and `qjs` take such a module for a script and
report `Unexpected token '{'` at `1:1` instead of the refused word and line;
`bintana-test.c`'s `module_detect` asserts both the module and the script cases,
and `make test` says `0/145 errors, 12 excluded` with the 23 refused upstream
tests listed at their real word and line.

`tests/widgets`' `testCuratedLanguage` asserts the
`import()` half (two spellings, refused at the word's column, and `import` and
`await` still names in a script) and is red on four assertions without the
patch; the top-level `await` half is `Modules`' (three spellings, at the
word's column), since it needed a module to be compiled at all.
### 14. A module compiled to be looked at can be thrown away

`JS_FreeUnevaluatedModule` in `quickjs.c`: `js_free_module_def` for a record
still `UNLINKED`, and `JS_FreeValue` for the value itself, whatever it is: a
module the context has linked or evaluated stays with the context, and the
value's own reference goes in every case (v0.19.0 is why; see the top). **It
unresolves the record first** (`js_unresolve_modules`): v0.19.0's resolution
can leave other loaded modules pointing at an `UNLINKED` record, and removing
those pointers before freeing it is what keeps them from dangling. Current
`Source.Check` uses the fake `<import>` C module and has no cycle back, but the
API holds for any loader. `Source.Check` and
`Source.Symbols` free what they compiled with it.

**`JS_FreeValue` never frees a module**, and nothing says so: a module value is
refcounted, but a record lives in the context's `loaded_modules` list until the
context goes, so freeing the value only drops a count. A script compiled to be
checked is collected; a module text compiled to be checked stayed. Measured on
`ide/modules/Designer.js` (136 KB) with `export` added: **923 KB a
`Source.Check` plus `Symbols`**, against 1.4 KB for the same text as a script --
and an editor checks the file on screen at every pause in the typing, so the
IDE would have grown by a megabyte a pause in any module file. With the patch,
0.3 KB. Stage 2 of the modules plan shipped with this, and stage 3 wrote it
down as open; the measurement is what made it the first thing stage 4 did.

**Dropping it does not fail to build** (the call goes back to being a
`JS_FreeValue`, so remove the calls with it): `tests/widgets`' `Modules` checks
a 1500-function module forty times and asserts the process grew by less than
4 MB -- 78 MB without the patch. **Not under `tests/asan.sh`**, and the reason is
a trap of its own: AddressSanitizer's quarantine holds what is freed, so the
resident size there measures the quarantine -- a *script* grew 1.3 MB a check,
and the assertion read 296 MB with the patch in; `quarantine_size_mb=0` makes
both 4 KB. The test skips itself when `ASAN_OPTIONS` is set, which `asan.sh`
exports. A memory assertion by RSS is an assertion about an unsanitized build.
### 15. The parser reports what a module exports and imports

*In patch 6.*

`JS_SYMBOL_EXPORT` and `JS_SYMBOL_IMPORT` for the handler of patches 6-10,
reported by `bta_module_report` once an `export` or `import` statement
has parsed, at the line of its keyword. **Every spelling of either ends in three
tables of the module** -- export entries, star exports, import entries -- so the
report reads the entries the statement added instead of hooking `js_parse_class`,
`js_parse_var` and the function parser one spelling at a time; a statement that
broke reports nothing, since its entries are half filled. `Source.Symbols`
hands them out as `Kind: "Export"` (`Name` the exported name, `default` or `*`;
`Parent` the local name) and `"Import"` (`Name` the local name, `Parent` the
imported one), with the specifier in a new field, **`From`** -- the handler
carries it in the slot a class keeps its base in, and the runtime moves it so
`Super` stays a base class. Two things that are easy to get wrong: an import's
local name is on the closure variable `add_import` made, and `var_idx` *is* that
variable's index (the first version searched the closure variables for an equal
`var_idx`, which is the module's import count and not the same number); and
`export default <expression>` stands for the engine's own `*default*` binding,
which is reported as no local name rather than leaking that spelling.

**Dropping it does not fail to build**: no row says `Export` or `Import`, so the
IDE offers a module's private names again, the outline marks nothing and F12
does not follow an import. `tests/widgets`' `Imports` asserts the rows of every
spelling and `tests/ide`'s `modules` phase what the IDE makes of them.
### 16. A compile reports the free names it uses

`JS_EnumFreeNames(ctx, compiled, cb, opaque)` hands the embedder every name a
compiled script or module looks up in the global scope, each with the line of
the use, once per use. **It reads the final bytecode, not the parser**: after
the last pass a name nothing in the file binds is an opcode carrying its atom
(`get_var`, `get_var_undef` for `typeof`, `put_var`, `delete_var`,
`make_var_ref`), and the walk is `JS_DebugLines`' -- the function, then its
constant pool -- with `find_line_num` for the line. A report from the parser
would have had to follow the scope analysis by hand; the bytecode is its
answer. A declaration at a script's top level (`define_var`, `define_func`,
`put_var_init`) is not a use; the `with_*` forms are not globals.

**What it is for is the load-time half of stage 4**: `bta_compile` notes each
file's free names (`note_uses` in `bta_module.c`), and `bta_modules_check`,
once every source has loaded -- and in a worker once its file has run -- refuses
a file that uses a name two modules export, with *`Use.js:12: 'Parser' is
exported by Csv.js and Ini.js: choose one with import`*. **The getter's throw
at the use was not enough, and the reason is order**: a file loaded between the
two owners read the first one's value in its top-level code, silently -- the
second owner only made the name ambiguous after. `Modules`' `ambiguousUse` is
that case, and with the check taken out it prints `EARLY function`.

**Dropping it does not fail to build** (the call is the only use): every file
loads, a name two modules export is refused only where it runs, and the
`Modules` and `Imports` assertions about the load go red.
### 17. Which module an export's binding belongs to

`JS_GetExportOrigin(ctx, m, name, &local)` answers, for an exported name of a
linked module, the name of the module whose own binding it is and that
binding's local name -- `js_resolve_export`, the engine's own walk through
`export { x } from`, `export *` and their chains; an `export * as ns` answers
the module it names, with `*`. **What it replaced was a comparison of values**:
`distribute` called a second exporter of a name a re-export when the two values
were `===`, which is right for a class or a function and wrong for a number --
two files each declaring `export let count = 0` passed for one owner, `count`
answered the first file's forever, and an increment in the second was
invisible. A review found it by asking the IDE, which counted files and warned
where the runtime was silent. An owner is now `<path>\n<local name>`, so one
binding handed out by several files is one owner and two bindings are two,
whatever they hold.

**Dropping it does not fail to build**: every owner is the file that
distributes, so a re-export becomes a second owner and refuses every use of
the name. `Imports`' `reexportValue` and `sameValue` hold both directions.
### 18. A module's own top-level names, and free names without `typeof`

*In patch 16.*

`JS_EnumModuleDeclarations(ctx, compiled, cb, opaque)` reports the closure
variables a module body creates itself (`JS_CLOSURE_MODULE_DECL`) -- its
top-level `let`, `const`, `function` and `class`, exported or not; an import is
another kind and `*default*` is skipped. `JS_EnumFreeNamesFlags` is patch 16's
walk with `JS_FREE_NAMES_SKIP_TYPEOF`, which leaves `get_var_undef` out.

**What it is for is a forgotten `export`.** Making a file a module turns every
name it does not export private, silently, and a file elsewhere that used one
finds out with *X is not defined* on the day that line runs -- a migration of
`bintana-project` lost `CONSTRAINT_SNET` (the second name of a `const` list)
past a careful pass and only a rich harness caught it. `bta_modules_check` now
refuses at load a file that reads a name some *other* module declares and keeps,
when nothing else in the program answers it (no global property, no script's
top-level binding), and **lists every such use**, not the first -- adopting
modules file by file is exactly when several are missing, and one per run is a
migration by trial. That list is also the answer to *what does this file have
to export*, which is why no verb for it was added. **`typeof X` is not a use**:
it asks whether a name exists, and `testModules`' own *private name stays home*
assertions are written that way -- which is how the first version, without the
flag, found the exemption by going red on three of them. An ambiguous name
still counts a `typeof`, since its getter throws for one as for any read.

**Dropping it does not fail to build** (the calls are the only uses):
`Modules`' `private`, `privateAnswered` and `exportNothing` go red.

### 19. A reference error carries the replacement hint

`JS_SetReferenceHintHandler(rt, cb, opaque)` gives the engine the sentence a
taken-away name should carry, and `JS_ThrowReferenceErrorNotDefined` writes it
into the message: `setTimeout is not defined: use Timer.After(delay, tick) —
the delay comes first`. The callback writes into a caller-provided buffer and
returns whether it knew the name, so it allocates nothing and is safe on a
worker; the table is `bta_replacements`, the same one `Runtime.Replacements`
publishes and `bta_close_hatches` deletes from.

**Why the engine and not the reporting.** The runtime's `reference_hint` adds
the sentence when an error is *uncaught*, which is the one moment it is read on
the terminal; a `catch` that shows `e.message` never reaches that road. The
message is the thing the application carries, so the hint belongs in it.

**The old reporting path stays.** A `ReferenceError` thrown by user code with
the engine's sentence (`throw new ReferenceError("setTimeout is not defined")`)
still gets the full sentence when it is uncaught; the engine's own message now
carries the suffix and `reference_hint` recognises that it is already there (its
exact-suffix parse no longer matches, so it adds nothing).

**Dropping it does not fail to build**: `ReferenceHint` goes red on the caught
message, and the uncaught path still prints once.

### 20. A class field is a member

*In patch 6.*

`JS_SYMBOL_FIELD`: a public instance field (`total = 0;`) is reported with its
class in `parent`, at its own line and with its documentation. A private field
is not reached as `this.name`, and a static one belongs to the constructor and
not to the instance, so neither is this kind. A computed name has no name to
report.

**What it is for is a rename.** `Refactor` can attribute `this.total` in a
method of `A` to the field `A.total` only if the parser says the field exists;
before this, a field was not a symbol at all, and `this.total` had no
declaration to resolve against. The host maps the kind to `"Field"` and the
editor renames the declaration and the `this.` uses of that class, leaving
another class's `this.total` alone.

**Dropping it does not fail to build**: `refs`' field assertions go red.

### 21. A failed call says what it called

`bta_throw_not_callable`, reached from `JS_CallInternal`'s
`not_a_function`: **`Database has no function Open`** for a member that is not
there, **`grid.rows.add is a number, not a function`** and **`local is
undefined, not a function`** for a value that is there and cannot be called.
The engine said `not a function` and nothing else, so a line with three calls
sent the reader to guess which -- and `Database.Open(path)`, the name another
library taught, is the first thing a new project writes. The wording was the
owner's: *Open is not a function* reads as if there were an `Open` of some
other kind.

**The interpreter has only the value, so the name comes from the caller's
bytecode, and only on the way to the error.** `bta_callee_name` takes the
calling frame's `cur_pc` (the instruction after the call), finds the call by
a linear walk from the start, and asks `js_stack_levels` -- `compute_stack_size`'s
walk, made to hand back its `stack_level_tab` -- how deep the stack was before
each instruction. The function sits at `level - argc - 1` for every call
spelling. `bta_slot_writer` then answers **the last instruction before the call
that left a value in that slot**: arguments are evaluated above it and never
write below, so conditionals and nested calls in the arguments do not matter.
`bta_describe_slot` names what that instruction read -- a global, a local, an
argument, a closure variable, `this` -- and for a property read recurses into
the slot its object came from: `this.grid.Refresh`, `handlers[...]` (an index
is not named). Anything else, a call's result or a literal, is no name, and
the old sentence is kept.

**Three guards, all about not naming the wrong thing.** The frame on top must
be a bytecode function, the call found must take the same `argc` the failing
call was given, and **`argv` must lie on that frame's own stack** -- a native
function that calls a value (`g.call.call(5)`) passes an array of its own, and
the call the JavaScript frame stopped at is the call *to* that function, not
the failing one. Measured: `g.call.call(5)` and `[1].map(5)` (which `map`
refuses itself, before calling) both keep `not a function`. The walk costs a
pass over the function's bytecode per failure and nothing per call; a failure
caught in a loop pays it every turn, which is a program already throwing on
purpose.

**Not covered**: `OP_apply` (a spread call, `f(...args)`) passes an array the
engine built, so its `argv` is not on the stack and it keeps `not a function`;
`new X()` is the constructor's own sentence; a value `bta_describe_slot` cannot
read through (`swap`, `perm`, an optional chain's merge) is no name.

**Dropping it does not fail to build**: `tests/widgets`' `NotAFunction` goes
red on five assertions, which is how it was watched to fail.

### 22. A form's names are in scope in its methods

`JS_SetFormScopeHandler` in `quickjs.h`: the parser asks the embedder, once per
class and before the class body, for the names that class's `.form` declares.
For a class that answers, every non-static instance method gets a hidden local
`<form>`, initialised from `this` at the method's entry, and a bare name from
the list compiles to a property read on it: `Btn1.Text` is `this.Btn1.Text`
without the `this.`. A function or arrow lexically inside the method inherits
the scope and captures the local; a constructor, a static member, a field
initializer, a nested class and a class with no `.form` do not. The name
`<form>` is not an identifier the lexer can produce, so nothing can collide
with it, and `JS_DebugLocals` skips it.

**The local belongs to the body scope, and `add_var`'s scope 0 is not it.**
A nested function reaches an enclosing local through its parent's scope chain
keyed by `parent_scope_level` -- the body scope -- and only falls back to
`find_var` when that level is not the argument scope. A var at scope 0 was
invisible: the resolver took the body for the argument scope and stopped, the
name became a global read of `undefined`, and the failure was inside the
nested function, not the method. `add_scope_var` at the body is both what
works and what is true: the binding lives as long as the body.

**`form_member` is read and cleared by `bta_function_begin`, at the entry of
`js_parse_function_decl2`.** The first version only read it, so every function
nested in a form method was taken for the method itself: it got its own
`<form>` local, initialised from its own `this` -- `undefined` in a normal
function -- and the bare names inside it failed.

**Parameter expressions run before `<form>` is bound.** In a method's
parameter list the hidden local is added only to the body scope, so `bta.form_class`
alone made `f(x = Lbl.Text)` compile to `<form>.Lbl` and fail with
`ReferenceError: <form> is not defined`. `BtaFunctionDef` now carries
`form_this` (this function's `this` is the form's receiver: a method, or an
arrow inheriting it) and `form_local` (`<form>` is in reach and captured). In
a parameter expression a control is read off `this` when only `form_this` is
true, off `<form>` whenever `form_local` is; an arrow inherits both, a plain
function there inherits neither and is not rewritten, and a function in the
body still captures `<form>`. `FormScope.ParamDefaults` asserts a parameter
default, an arrow in one, a destructuring default and a function in the body.

**`new` does not rewrite, and that is a semantic rule and not a test
workaround.** A control is an object and never a constructor, so the
identifier after `new` stays a name: `new Config()` is the project's class even
when the form has a `Config` part. Without it `examples/uptime` (`new Config`)
and `tests/widgets` (`new Split`) both failed with *not a constructor*; those
controls are renamed now, but the rule stays because a class local to a method
can be declared after the `new` that constructs it.

**A reserved name is refused at load, and the tree paid the renames.**
`bta_form_scope_install` builds the project's top-level names with
`bta_symbols` (a variable is top-level when its line is outside every function
span) and adds the runtime's; `check_form_names` walks a `.form`'s `children`
and `components` before building and refuses a control that would take one:
*`'Config' is also a class in Config.js: rename the control`*. The tree renamed
`Config`→`Cfg` (uptime), `Split`→`Split1` (the IDE and widgets),
`Message`→`TxtMessage` (GitForm), `Grid`→`Grid1` (invoices, sales, sheets) and
`Sheet`→`SheetView` (ReportForm). The map also omits a reserved name, which is
the compiler's half: a form built in code cannot shadow a class either.
`lib/check`'s `Names.formReserved` says the same rule on the `.form` while it
is being edited, so `bintana check` and the IDE's Problems panel report the
control before a run reaches the loader.

**A bare form name is read-only.** `Btn1.Text = ...` is a property of the
control, but `Btn1 = ...`, `Btn1++` and `delete Btn1` would replace or remove
what the `.form` bound; they are refused where they are written, with the
sentence that says `this.Btn1`. `delete Btn1.Tag` is a property of the control
and is allowed. This is the review's recommendation, not the plan's rule 3
(which compiled the assignment to `this.Nombre`); removing the block is the
way back.

**Dropping it does not fail to build**: every `.form` name becomes an ordinary
free name again, so `tests/widgets`' `FormScope` fails with a `ReferenceError`
on the first bare control and `tests/ide`'s project-pass assertion goes back to
the old *write this.Label1*. `FormScope` is the end-to-end probe:
`./tests/run.sh widgets FormScope` checks read, write, call, a nested
control, a `Timer` part, a nested function, an arrow, a local, a parameter, a
parameter default and its destructuring, a
control made in code, `this.`, the read-only refusals, a class with no
`.form`, a nested class, the constructor and a static member.
`docs/notes/form-scope.md` is the design record and the measurements.

### 23. A debugger expression reads a form's names

*In patch 22.*

The bytecode gains `bta.form_class`, the form class a function may use
-- set by the parser for an instance method, inherited by a function or arrow
parsed inside it, and `JS_ATOM_NULL` everywhere else. The atom is duplicated
onto the function def, moved to the bytecode in `js_create_function`, and freed
with it; the parser's own copy is saved and restored around a nested class, so
the class a method belongs to is the class whose `.form` is in scope.

`JS_DebugEval` asks `JS_SetFormScopeHandler` for that class's names, finds the
hidden `<form>` value -- a local of the method or the closure variable a nested
function captured, or `this` when the method is stopped at its first statement,
before the local is set -- and adds each name as a parameter of the synthetic
expression function, read with `JS_GetProperty`. **The last two were wrong until
the rebase onto v0.19.0**: `<form>` was looked for among an arrow's captured
names by the check that skips every name a program cannot write, so in a callback
`Lbl.Text` was *Lbl is not defined*, and so it was at a breakpoint on a handler's
first line. The fork's `bintana-test.c` stops in both. They go **after** the frame's
own and outer names, so a local or a closure of one spelling still wins, and a
form name that already is one of those is skipped. A frame with no class (a
static member, a constructor, an ordinary function) pays nothing.

**Dropping it does not fail to build**: `tests/widgets`' `DebuggerForm` stops in
a form's `Form_Open` and reads `Lbl.Text` in the immediate window; without the
class atom the answer is *ReferenceError: Lbl is not defined*. The values panel
still shows `this` and not 98 control rows: what a method names bare is an
expression the box answers, and the control is under `this` for the tree.

### 24. A compile reports a form's bare uses

*In patch 22.*

`JS_SetFormUseHandler`: the identifier path reports every bare name it resolves
to a form's scope, with the 1-based line and column it was written at. It is
called after the read-only/`delete` refusal and only on the road that really
rewrites the name, so `this.Btn`, a local, a parameter, a static member, a
constructor, a string and a comment are not reported. `new Btn` is not either.

It exists for a rename. A pattern over a form's `.js` cannot tell a control
from a local of the same spelling, and the compiler is the only thing that has
already answered which is which. `Source.FormUses(text, class, names)`
compiles the text under a **temporary one-class scope** (`bta_form_scope_push`/
`pop`, which restores the project's handler when it goes) with this handler
installed, and hands back `{ Name, Line, Column }` in source order; the IDE's
`FormFiles.renameHandlers` replaces exactly those positions before its `this.`
and handler patterns run.

**Dropping it does not fail to build**: the call is the only use. `tests/ide`'s
`prefixes` phase renames a control whose handler and bare reference both move,
and a local of that name that does not; without the patch the bare reference
keeps the old name and the assertion says so.

### 25. The form-scope handler can be read back

*In patch 22.*

`JS_GetFormScopeHandler`: the current handler and its opaque, so a compile that
installs a one-class scope can put the project's back when it is done.
`Source.Check(text, class, names)` is the caller: with a form's class
and the names its `.form` declares, the text is compiled **as that form's own
file** -- a bare `Btn = 1` or `delete Btn` is the compiler's refusal, a local
still wins -- which is what an editor underlines while the file is typed, long
before the form has to load. The one-class handler is static in `bta_source.c`
and the project's handler is untouched; `bta_form.c`'s temporary stack is for
`Source.FormUses`, whose compile is a different question.

**Dropping it does not fail to build**: the getter is the only use, `Source.Check`
compiles without the names, and `tests/ide`'s project pass goes back to accepting
`Btn = 1` -- the assertion is *a bare assignment to a control is refused by the
syntax check*.

### 26. A `for` loop cannot assign a form's control

*In patch 22.*

The head of a `for (... of/in ...)` is an assignment on
every turn, so `for (Btn of ...)` would replace the control the `.form` bound,
once per element. The sentence says *a for loop cannot assign it; write this.Btn
if you mean it*; `for (Btn.Text of ...)` is a member and stays, a local of the
same name is a local, and `this.Btn` is the explicit escape hatch.

**Dropping it does not fail to build**: `tests/widgets`' `CuratedLanguage` and
`FormScope` compile `for (Btn of [])` under the form's names; without
it the loop compiles and assigns `form.Btn` on every iteration.

**It was the third place that asked, and the wrong kind of place.** Each asked at
the identifier, from the token after it or from a flag the caller had set, so a
spelling nobody listed went through: `++Btn`, `(Btn) = x`, `[Btn] = x`,
`({ a: Btn } = x)`, `for ([Btn] of x)`, each replacing the control. And the flag
of a `delete` outlived its operand: `delete this.rows[Btn]` was refused. One
question replaced the three (`bta_refuse_control`), asked where the parser turns
what it compiled into a target: `get_lvalue`, which every assignment goes
through, and `js_parse_delete`. **A rule about what an expression is used for is
asked where it is used.** The fork's `bintana-test.c` has the spellings.

### 27. The form scope handler knows the file

*In patch 22.*

`JSFormScopeHandler` gains `filename`, the name the compile was given: the
parser passes its own source name and `JS_DebugEval` the frame's bytecode file.
A class short name is not unique -- the root `Stepper.form` and
`Gadgets/Stepper.form` both say `class Stepper` -- so the runtime keeps the
`.form` path with each candidate and answers the one beside the file; without a
file of its own it falls back to the first, which is the old answer.

**Dropping it does not fail to build**: the compiler reads the first candidate's
names for both classes. `tests/widgets`' namespace test is the one that says so:
the root class names `Down` and the namespaced one `Bump`, and with the file
ignored the root's setter answers *ReferenceError: Down is not defined*.

### 28. `==` is `===`, and `__proto__`, `using` and `var` are refused

`JS_SetCuratedSyntax(rt, true)`, which `bta_new_context` calls, changes four
things in the parser:

- **`==` and `!=` compile to `===` and `!==`** (`OP_strict_eq`,
  `OP_strict_neq`, in `js_parse_expr_binary`): the spelling stays and the
  conversion goes. `0 == ""`, `1 == "1"`, `"" == false` and `null == undefined`
  are false, and `Decimal` was the repository's own case (D4 of the October
  audit: two equal decimals answer `a != b` true, which is identity, and
  `new Decimal("1") == 1` read the text and answered true; it is false now).
  **The one idiom this changes is `x == null`**, which no longer catches
  `undefined`. Nothing in this tree wrote `==` outside a string.
  **The first version refused `==` with a `SyntaxError`**, the way
  `localeCompare` is refused; it was reverted the same day (the patch's second
  commit), because `==` is not a broken promise like `localeCompare` but the
  language's own documented spelling, and refusing it broke every snippet that
  used it. Making it strict keeps the code and drops the conversion.
- **`__proto__`** as an object literal's non-computed key -- `{ __proto__: p }`
  and `{ "__proto__": p }` compile to `OP_set_proto`, which is
  `setPrototypeOf` by syntax and survived the accessor's deletion -- a
  `SyntaxError` reported on the key by seeking back to it; and after `.` or
  `?.`, where a read answered `undefined` and a write made an own key called
  `__proto__`. A computed key and `JSON.parse` make an own key and are
  untouched.
- **A `using` declaration**, a `SyntaxError` in `is_using`, which every road to
  one asks: the syntax compiled, but nothing the runtime hands out is
  disposable and, with `Symbol` gone, a program could not make anything that
  is. `using` as a name is still a name; `DisposableStack`,
  `AsyncDisposableStack` and `SuppressedError` went from the global object with
  rows.
- **`var`** (2026-12-02), a `SyntaxError` at the word -- asked where the
  caller still stands on it (a statement, a `for` head, `for (var x in/of`),
  and again in `js_parse_var` for `export var`, which has read past it and so
  points at the name. Function scope, hoisting and a second declaration of the
  same name accepted are the traps; `let` and `const` are the two words, and
  nothing in this tree wrote `var`. A property called `var` is a name.

**A switch and not unconditional, unlike patches 5 and 13**, because upstream's
own tests rely on `==` converting: unconditional, the fork's `make test` would
stop being a check on a rebase. Off, the parser is upstream's. On the runtime
and not the context, so `Source.Check`, a debugger expression and a worker's
code are the same language.

**Dropping it does not fail to build**: `==` converts again and the two
spellings compile. `tests/widgets`' `CuratedLanguage` asserts what `==` and `!=`
answer across types, each refusal with its line and column, and the spellings
that still compile; with the switch off it is red on all of them.

### 29. `import optional` names a module that may not be there

`import optional { GiacFlow } from "giacflow"` leaves `GiacFlow` undefined where
the library is not installed, and is an ordinary import where it is.
`JS_SetOptionalModuleHandler` is the embedder's answer to whether it is there,
asked before anything is looked for (`module_there` in `bta_module.c`).

**A task had no way to use an optional library.** A worker has the libraries
its file imports and no others, and an ordinary import of a missing one stops
the load -- of the whole program, since the task's file is in `sources`.
`bintana-math-papper` did not start without `giacflow`, which its `uses` marks
`giacflow?`, and nobody had seen it on a machine that has it.

- **The ordinary `import` did not change.** Making an import of a `name?`
  library answer undefined by itself was the other road, and was rejected: the
  statement would mean two things by what another file says of it.
- **Only absence is forgiven.** A library that is there and does not load, or
  does not export the name, is the error it always was, which is why the word
  is not `try`.
- **`with { optional: "true" }` was the road with no parser change**, and was
  rejected for how it reads.
- **`optional` is a word only in front of a `{`**: `import optional from "x"` is
  a default import. It is compared with the source text and not with an atom: a
  new one would move the numbers of the atoms in the bytecode upstream ships
  compiled.
- **The absent module is one per importing file**, a C module with the names
  that file asks for and nothing in them. An ordinary import of the same
  module in the same file makes the request an ordinary one.

**Dropping it fails to build**, unlike the rest: the runtime installs the
handler. `tests/widgets`' `Imports` asserts it in the window's thread and in a
worker, and `bintana-test.c` each spelling.

## The language: what the curation took and what it left

- **A worker gets the whole `Locale`, in a catalogue of its own.** The
  `GHashTable` lives in a `GPrivate`, so every thread has one; the main thread
  can reload its own with `Locale.Current` while a worker reads its own, and
  neither frees the other's. `bta_locale_init_for` builds the worker's from the
  same `po/` directories with the language the application had at `Start`, so
  a task translates with the words it started with. `Read`/`Write` are the
  catalogue editor's pair and touch no catalogue at all, so they come too. The
  object is still built from **the same `locale_props` table**, so the surface
  has one definition and the extractor and the docs see one list. The assertion
  is `testTask`'s: a worker orders `Ana` before `Bruno`, folds `Córdoba`,
  translates `Name:` as `NOMBRE:`, and keeps `zz` after the main thread has
  changed `Locale.Current` back to `""`.
- **The template is copied before the arguments are converted, and that is not
  about threads.** `bta_locale_lookup` returns a pointer into the catalogue;
  `bta_locale_format` then calls `JS_ToCString` on the arguments, and a
  `toString` can assign `Locale.Current` and free the entry the template points
  into. A lock around the lookup does not help -- the pointer outlives it -- and
  holding one across the conversion deadlocks the reload. Copying the template
  at the top of `bta_locale_format` makes one call see one catalogue. This is
  the same-thread half that a per-worker table does not fix by itself.
- **A wrong answer that looks like the right tool is worse than a missing one,
  and `localeCompare` was the case that proves it.** With no ICU it compared
  code units, so `"Álvarez".localeCompare("Zapata")` was `1` -- and measured,
  `list.sort((a, b) => a.localeCompare(b))` returns **exactly** what
  `list.sort()` with no comparator returns. It was not a rough approximation of
  alphabetical order; it added nothing at all, while carrying the name of the
  thing that would. Five documents warned about it and nothing ever argued for
  keeping it. It is a `TypeError` naming `Locale.Compare` now.
  **The refusal lives in `rad.js` and not in `close_hatches`** for one reason
  worth reusing: a deletion says only *not a function*, while a replacement can
  say what to use -- the same bargain as the QuickJS patch that made the
  extensibility refusal name its property. Either place would have reached both
  sides; **a worker calls `bta_close_hatches` too** (`bta_task.c`, right after
  its own `task_delete` list, which is about main-thread globals and not about
  hatches), so the `gone[]` list is one catalogue and not two. The worker used
  to get a **different sentence**, because `Locale` was not installed there at
  all and sending it to `Locale.Compare` would have been the second wrong
  answer in a row; `bta_locale_init_for` gives a worker its own catalogue and
  the whole `Locale` (`ISSUE-worker-locale-order`, deleted as answered), so it
  is one sentence on both sides now.
- **The bare `sort()` is the half of that which cannot be refused**, and after
  the refusal above it is the one that stays silent. It gives the same wrong
  order and never consults the locale -- a comparator-less `sort` compares UTF-16
  code units by specification, so this is true on every desktop and under `C`.
  It cannot go the same way as `localeCompare` because it is *right* almost
  everywhere it is used: all 26 bare sorts in this tree order paths, file
  extensions, class names, namespaces and the keys of a bag, and **not one of
  them sorts text a person reads**. So this one is documentation and an
  assertion rather than a refusal, and `a < b` is in the same position.
  There is deliberately **no `Locale.Sort`**: `list.sort(Locale.Compare)` is the
  whole of it, nothing in the tree wants more, and a name gets published when
  something needs one -- the rule `close_hatches` states when it empties
  `Object`. Speed was looked at as the need (2026-12-24) and is not one:
  `Compare` keeps the collation keys it works out, so every sort that uses it is
  faster, by two fields or downwards too, which a `Sort` would not do.
- **`RegExp` is gone and regular expressions are not, which is the whole of what
  taking the name buys.** `/x/g` is syntax and still makes one, so the removal
  could only ever reach `new RegExp(p, flags)` -- the engine built from a
  *string* -- and that is the half worth having: a dynamic pattern has one
  spelling now, `Regex`, which captured the constructor before `close_hatches`
  ran. `RegExp.prototype.constructor` goes with the name, or
  `(/(?:)/).constructor` hands the function straight back; what that read falls
  through to is `Object`, which cannot make a pattern. The documents said for
  years that this "would buy little" and left it; `architecture.md` and
  `runtime-api.md` now say what changed, and the 14 `new RegExp(…)` in the IDE
  and `tests/styles` are `Regex` and literal patterns.
  **And the literal stopped being a second contract on 2026-12-02.** It was
  kept only because a global's deletion cannot reach syntax, never on merit.
  Now it is a way to write a pattern for `Regex` (`new Regex(/\d+/)`, which
  reads `source` and the `imsu` flags) and runs nothing itself: rad.js
  replaces `RegExp.prototype.test`, `exec` and the `Symbol.replace`/`split`/
  `match`/`matchAll`/`search` hooks with refusals that name the `Regex` call,
  *after* capturing `exec` for `Regex`'s own use. Three things measured on the
  way: a hook must be **replaced, not deleted** -- `"axb".replace(/x/, "-")`
  with no `Symbol.replace` reads the pattern as the text `"/x/"` and answers
  `"axb"`; the engine's `test` looks `exec` up on the object, so `Regex` calls
  the captured `exec` and never `test`; and `new RegExp(re)` with no flags
  **shares the compiled bytecode** (`js_regexp_constructor`), which is what
  lets `compiledPattern` cache one template per pattern and hand each `Regex`
  a copy with its own `lastIndex`, so `new Regex(/x/)` in a loop compiles once.
  `Symbol.match` stays a function, or the engine would stop knowing a literal
  for a pattern (`IsRegExp`). The metadata host evaluates `forms.js` without
  rad.js, so a `Regex` there is made when first asked.
  **And the flag that was only reachable through the constructor is
  `{ Unicode: true }`.** Measured: without it `\p{L}` does not throw -- it
  compiles and matches the literal text `p{L}`, so a Unicode pattern that is not
  a literal was silently wrong rather than missing -- and `.` counts UTF-16
  units, so an emoji is two matches. `Matches` steps a **code point** on an empty
  match under it, which is what `Symbol.matchAll` does; stepping a code unit
  would start the next match inside an emoji.
- **The editor's find bar is a different regex engine, and three differences are
  the kind a pattern notices.** `SourceEditor.Search(text, { Regex: true })` is
  GtkSourceView's `GtkSourceSearchContext`, which compiles with GRegex/PCRE2 --
  read from 5.20.0: `compile_flags = G_REGEX_MULTILINE` always, `CASELESS` when
  the setting says so, `G_REGEX_MATCH_NOTEMPTY` at match time -- and GLib turns
  PCRE2's UCP on for every pattern (2.74 and later). So in the find bar `^` and
  `$` match at every line whatever the pattern, `\d`/`\w`/`\b` are Unicode-aware
  (`ñ`, `٣`), `$` also matches before a final newline, and PCRE2 grammar
  (`\p{L}`, `\K`, atomic groups) is available. In a `Regex` the same text is
  ECMAScript: ASCII `\w`, one line unless `{ Multiline: true }`, `\p{L}` behind
  `{ Unicode: true }`. Two engines in one application, documented where each is
  read -- `library.md`'s `Regex` section, the `Search` row, the `SourceEditor`
  page and `widgets.md` -- because a find bar and a lint that share a pattern
  otherwise disagree in silence.
- **A runtime answer must not be breakable by what the program did to `Error`.**
  `Source.Check` returns `{Message, Line, Column}` and the position
  has exactly one source: a QuickJS error carries no `lineNumber`,
  `columnNumber` or `fileName` (measured, all three `undefined`), so
  `check_position` parses `<check>:LINE:COL` out of `.stack`. That made two
  ordinary assignments break it silently -- `Error.prepareStackTrace` replaces
  the string, `Error.stackTraceLimit = 0` empties it, and both returned
  `Line: 0, Column: 0` for source whose answer is `2:9`, **with the message
  still correct**, so the IDE underlined the first character and nothing said
  why. The second is the likelier: it is what somebody sets to quieten a log.
  `js_check_source` neutralises both for the length of the compile and hands
  them back untouched. The rule generalises: **when a runtime verb reads
  something the program can configure, it reads its own copy.**
- **`for...in` is safe from the builtins, and not for the reason the manual gave
  for years.** It said *nothing can put anything on a prototype any more*, which
  was three claims stacked and only one true. Measured: `for...in` over `{a:1}`
  answers `[a]` -- `toString` and its siblings are reachable (`"toString" in {}`
  is `true`) and simply **non-enumerable**, which is the engine's doing and has
  nothing to do with emptying `Object`. So the safety is real and would survive
  any further curation. But `Object.prototype.x = 1` worked, and from then on
  `for...in` recited `x` over every bag in the program -- and the program could
  not defend itself, since `freeze`, `seal`, `preventExtensions` and
  `isExtensible` all went with `Object`'s statics. There was a verb for it,
  `Application.ProtectPrototype()`, which nothing called.
  **The runtime closes it now** (2026-12-01): `bta_close_hatches` ends with
  `JS_PreventExtensions(Object.prototype)`, in every host and every worker,
  after the prelude has replaced what it replaces and before any project or
  library runs; project code is strict, so the assignment throws a `TypeError`
  where it is written, and the verb went with a row. Not `freeze`: an existing
  member can still be replaced. **And the third road was syntax**: the
  `__proto__` accessor's deletion never reached `{ __proto__: p }`, which the
  parser compiles to `OP_set_proto` -- a plain object with a prototype of the
  program's choosing, whose enumerable keys `for...in` recited, closed
  prototype or not. Fork patch 28 refuses it, and `.__proto__` with it.
  `tests/formfuzz`'s `proto` mutation had been written that way and so never
  put a `__proto__` key in a `.form` at all; it uses `JSON.parse` now.
  **`Dictionary.Keys` is immune** to all of it -- it is the `Object.keys`
  `rad.js` captured, own and enumerable.
  Do not file this under the `in`-operator trap above: that one is about
  **non-enumerable** inherited names, which `for...in` never sees. Two different
  mechanisms, and confusing them is how somebody fixes the sentence and leaves
  the bug.
- **Every name the runtime looks something up by is ASCII, and that is narrower
  than the language it is written in.** QuickJS takes `Peón` as an identifier --
  `Source.Check("class Peón {}")` answers `null` -- and
  `is_identifier` does not: `bta_runtime.c`, `bta_form.c` and `bta_task.c` each
  keep a byte-at-a-time copy on `g_ascii_isalpha`. It covers a `.form` node's
  `type` and `name`, `startup` and `entry`, and a `Task` subclass. **The three
  copies refuse three different things with three different sentences**, so a
  single fix does not cover them and reading one tells you little about the
  others: `bta_runtime.c` answers *"'%s' is not a valid class name"*,
  `bta_form.c` answers *"form: '%s' is not a usable control name"* and is about
  the control's `name` rather than its `type`, and `bta_task.c`'s is not a
  refusal at all -- a folder it cannot spell contributes no namespace prefix and
  what is under it stays findable by its bare name, which is deliberate and says
  so. A *file* called `Peón.js` is indexed; it is the class the code declares
  that has to be spellable, and that is refused later at lookup with the first
  sentence, which is what makes it read as *the class is missing*.
  Documented in `formats.md` and `llm/forms.md` rather than widened: reading
  UTF-8 means unifying three copies first, to enable something nobody has asked
  for, and a class name is also a file name.
- **`Object.assign` is not in this language, and nothing says so until the window
  closes.** `saveWindow` used it for a day and `Form_Close` threw `not a function`
  -- on the commonest way out, which no suite phase drives except `session`. It
  was green in `designer`, `widgets` and `api`; only the `session` prefix saw it.
  Run the prefix that ends at the *file you changed's own phase* and not only the
  nearest one.
**`tests/ide` always passes a project, so `Form_Open`'s no-project branch is
  never taken.** Reading a field in `refresh()` that only `listFiles()` fills
  crashed `bintana ide` on startup with every one of the 967 assertions still passing —
  the welcome-page ones included, because the crash happens *after* them. Anything
  `refresh()` touches has to be declared as a class field (which is what the note on
  those fields says), and the driver now calls `ide.refresh()` on the welcome page
  to cover it.
- **`Regex.IsMatchAt` is the sticky flag on a second compiled copy**, made
  the first time it is asked, because `#re` is compiled with `g` for
  `Matches` and a `y` on it would change what every other method answers.
  It exists because the rest of `Regex` could not ask "does this match
  *here*" without `slice` + `^`, which made `bintana check` quadratic
  (docs/agents/profiling.md); lookbehind (`(?<=…)`) is in QuickJS's
  `libregexp` and is the way to ask what comes before a place. `^` under
  `IsMatchAt` is still the start of the text, not of the place.
- **`Regex.Replace` hands its function one argument, and JavaScript's habit is
  three.** `(m, g1) => "x" + g1` wrote `xundefined` per match with nothing
  said, and `(m) => {}` wrote `undefined`; the contract lived in a comment.
  A function declaring a second parameter is refused before anything runs
  (`Function.length`, so `(m, g = 1)` slips through -- it is the habit that is
  caught, not every spelling), and an answer that is not text or a number is
  refused naming the match. `new Regex("x", "i")` -- RegExp's flags -- is
  refused as a string; walked by `for...in` it was its indices and the refusal
  said `'0' is not one of its options`.
- **`JSON.stringify` writes `NaN`, both infinities and an `undefined` in a list
  as `null`, and says nothing -- so `File.SaveJson` refuses them.** A `0 / 0`
  in a setting came back from the file as a null nobody stored. The check is
  `SaveJson`'s replacer, which sees each value after its `toJSON` exactly as the
  text will, and a `WeakMap` from each holder to its path is what lets the
  refusal say `items[3].x` and not `x`. **There is deliberately no option to
  allow them**: `File.Save(p, JSON.stringify(v, null, 2))` is that option
  already, and the refusal says so. `JSON.stringify` itself is left the
  language's, and an `undefined` in an *object* is still a key that is not
  there. A `Record` never reaches this: `Field.Number` refuses a non-finite
  value on the way in.
- **`key in bag` asks the prototype, and the curation did not take
  `Object.prototype` away.** Every plain object still inherits `toString`,
  `constructor` and `valueOf` (and `hasOwnProperty`, until it went with a row
  on 2026-12-01), so `Settings.Has("toString")`
  answered **true**, `Settings.Get("toString")` answered a **function** for a
  name nothing ever set, and `Record.Load` silently **dropped** an unknown key
  called `toString` or `constructor` -- breaking the documented promise that a
  key the record does not describe survives the round trip, which exists so an
  older program cannot delete a newer one's field by saving the file. A declared
  field whose file key is inherited read the inherited function and complained
  about a key nobody wrote.
  **`for...in` is not the trap** and never was: `Object.prototype`'s members are
  non-enumerable and are never recited. The trap is `in`, and a plain `bag[key]`
  read used as a boolean -- `taken["toString"]` is a function, which is truthy.
  `Dictionary` had it right from the start (`hasOwn.call`, in `Dictionary` in `rad.js`) with
  the reasoning written above it; `Settings` and `Record` are the two that did
  not reach for it, and `Settings` disagreed with itself -- `Keys()` used the
  captured `ownKeys` while `Has` and `Get` beside it used `in`. **Own keys or
  the prototype answers: `hasOwn.call(bag, key)` inside the prelude,
  `Dictionary.Has(bag, key)` outside it, never `key in bag`.**
  `rad.js` itself had three more, found last: `regexFlags` accepted
  `new Regex("x", { constructor: true })` because `"constructor" in REGEX_FLAGS`
  is true and then appended the inherited *function* to the flags string, so the
  refusal came out as a syntax error about garbage; and `Table.Insert`/`Save`
  asked `k.Column in decided` about a serialised row. **A bag of own values is
  never asked with `in`** -- the class that had it right from the start is the
  one to copy.
- **The JS stack budget is bytes, and what it buys is levels -- a different
  number in each build.** `JS_SetMaxStackSize` is what stops a recursive walk of
  a widget tree before it reaches the real end of the stack, and the walks are
  recursive because the data is: the serialiser, the loader, the designer.
  Measured, serialising a tower of `Panel`s: **2 MB is a hundred levels in an
  ordinary build and ten under AddressSanitizer**, whose frames are about ten
  times fatter. Ten is exactly the depth of `MainForm.form`, so the sanitized
  suite had no headroom whatever and `tests/ide` failed in the `projects` phase
  with `Maximum call stack size exceeded` -- green in every ordinary run, red
  under the sanitizer, on a tree nobody had touched. Which is precisely the false
  failure `tests/asan.sh` exists to avoid producing rather than to produce. The
  budget follows the build now (6 MB under a sanitizer, 25 levels), both numbers
  well under the thread's 8 MB so a runaway still throws instead of crashing, and
  `tests/widgets`' `DeepSerialize` asserts fifteen levels in whatever build is
  running. **If you make a walk of the tree deeper per level, that is the number
  to re-measure.**
- **What a trip from JS into C costs here, measured**, because more than one
  design decision turns on it and guessing has gone both ways: a trivial getter
  is **290 ns**, a two-argument method **465 ns**, a string setter **505 ns**, and
  a method that returns a fresh object (`Bounds()`) **1,570 ns** -- 200k
  iterations each, QuickJS, no display. So a 16 ms frame holds tens of thousands
  of calls, not hundreds; and **an accessor that allocates an object is 3-5x one
  that returns a number**, which is the argument for `TextWidth(s)` over a
  `TextSize(s)` returning `{Width, Height}` in anything called in a loop.
  The other half of the same measurement: **filling a JS array costs 405 ns per
  element**, so feeding a batched call costs about what making the calls would
  have. QuickJS is an interpreter and the interpreter is the floor -- batching an
  API buys ~2x, never 100x. The table is in
  [`docs/architecture.md`](../architecture.md#what-a-call-across-the-boundary-costs),
  and the cairo half of it in
  [`docs/widgets.md`](https://github.com/getbintana/bintana-docs/blob/main/docs/widgets.md#drawingarea-and-painter).
- **A `JSValue` string is not `malloc`'d, so `tests/asan.sh` cannot see you free
  it and use it.** QuickJS here has its own **arena allocator**:
  `js_malloc_rt` -> `js_arena_malloc`, and `js_arena_free` does **not** call
  `free()` for a small block -- it pushes the block back onto
  `rt->arena_state.free_arena_list` and hands it to the next allocation of the
  same size class. Only a *large* block goes to `rt->mf.js_free`, which is the
  system one. AddressSanitizer poisons what went through the interposed
  `malloc`/`free`, so **every small `JS_FreeCString` is invisible to it**: the
  memory is free and the sanitizer has no idea, and the next `JS_NewString` in
  the same class has usually already overwritten the bytes.
  Measured, deliberately, on the use-after-free this verb had on its own refusal
  path -- `JS_FreeCString(ctx, type)` and then `JS_ThrowTypeError(ctx, "Members:
  '%s' is not a class", type)`, which is the **only** line in the function that
  throws and therefore the only one anybody ever reaches by mistyping a name.
  `tests/asan.sh` over `widgets` reported **nothing**, and neither did it with
  `quarantine_size_mb=256:thread_local_quarantine_size_kb=8192`, which is the
  setting that exists exactly to stop a recycled block from looking live. The
  test was green in both runs, so the only way that bug was ever going to be
  found was by reading it.
  **So the oracle this file leans on is narrower than the file says.** "Both
  memory bugs this codebase has had were use-after-free... the sanitizer says so
  on every machine" is true of the *GTK* ones, where glib's allocator is the
  system's, and **false of anything that is a `JSValue`, a `GBytes`, or a glib
  slice**: read the C, and do not treat a clean `asan.sh` as evidence. A
  *large* `JSValue` string -- past the arena's threshold -- does reach `free()`
  and is caught, so the family is invisible exactly where a short name puts you.

## Class ids: per runtime, kept in one variable

`JS_NewClassID(rt, &id)` in quickjs-ng numbers a class by **the runtime that
asks first** (`rt->class_count`) and writes it into `id`, which in this tree
is a `static` shared by every runtime in the process -- the main one and each
`Task` worker's. The invariant the code relies on without saying so: **the
main runtime registers every class first**, and a worker reuses its number.
The graphical host meets it by registering everything at boot. The console
host loads its drawing module on first use (2026-11-13), and a `Task` that
touched `Bitmap` before the main thread had drawn registered it first: the
worker's runtime has fewer classes, so `Bitmap` got a low number, the main
runtime later registered it over a class it had already given that number,
and the next collection asserted in `gc_decref_child`. The core now loads the
module on the main thread when a task starts (`bta_task_starting`). **A class
that may be registered lazily must be registered by the main runtime before a
worker can exist** -- not "eventually", and not from the worker.
