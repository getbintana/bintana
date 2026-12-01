# Debugging: what was built, and the plan for the rest

**Stages 1 to 4 and 6 are built** (2026-09-13): breakpoints, conditional
breakpoints and logpoints, stopping, stopping where a throw happens, the call
stack, standing in a frame further up, its arguments and variables by name,
step into / over / out, run to the cursor, an immediate window, watches, and
changing a value -- and hit counts (2026-11-05), the half of point 2 that was
left. **All eleven.**
Stage 5 -- the bytecode patch, which was about what the hook costs and not about
what the debugger does -- is [retired](#stage-5-retired-by-a-second-dispatch-table):
a second dispatch table took the hook out of the ordinary road (2026-10-29). The
one thing deliberately not built first is [at the end](#dap-the-plan-to-evaluate).

This document is the design as well as the record: what *is* settled is recorded
as settled, with the number or the prior art that settled it, so that whoever
picks up the rest does not have to have the argument again.

## Why this is the gap that matters

Put the IDE beside the environments the [README](../README.md) names — Visual
Basic and Gambas — and beside Delphi and Lazarus, and four things were missing:
a debugger, packaging, a form bound to a table, and printing. Three of the four
had a substitute then. Exporting handed over the project tree; `SavePdf` wrote
the page a printer would; a screen over a table was written by hand, twice, in
[`examples/quote`](../../examples/quote) and [`examples/clients`](../../examples/clients).

**Debugging had none.** It was `Logger.Debug`, save, run, read the pane. Every
other environment in this family has had breakpoints since the nineties.

## What *complete* means

The list a design here is judged against. It is what Visual Basic, Gambas and
Delphi all have, and none of the eleven is optional:

1. a breakpoint on **any** executable line, set and cleared without restarting
2. a conditional breakpoint, and one that only counts or logs
3. stopping on an **uncaught exception**, with the locals still alive
4. pausing a program that is running
5. step over, into, out, and run to the cursor
6. a call stack, and **standing in a frame further up** to see *its* locals
7. locals, arguments, `this` and closure variables **by name**, expanding
   objects and arrays
8. watches, re-evaluated at every stop
9. an immediate window: evaluating an expression in the **selected** frame
10. changing a value and carrying on
11. the gutter showing the breakpoints, and the stopped line highlighted

## The four ways in, and why only one of them arrives

**A. Instrument the source** — rewrite each `.js` as it loads, putting a call at
the head of every line. Touches no engine.

It gives 1 (partly), 8, 9 (partly) and 11, and **fails at 5, 6, 7 and 10**,
which is most of what a debugger is. It cannot stop inside an expression or in a
one-line arrow; the locals are reachable only through a direct `eval`, which
means reopening the hatch `close_hatches` shuts
(`runtime/src/bta_runtime.c`); there is no way to stand in a frame further up;
and **the program being debugged is not the program that runs**. *Prior art:*
this is how coverage meters work (istanbul, nyc), not debuggers. **Refused.**

**B. Patch the interpreter.** Gives all eleven. What is striking is how much is
already there and merely private:

| in `vendor/quickjs/quickjs.c` | what it is |
|---|---|
| `JSStackFrame` — `prev_frame`, `cur_func`, `arg_buf`, `var_buf`, `var_refs`, `cur_pc` | the whole stack, with each frame's arguments and locals: points 6 and 7 |
| `JSFunctionBytecode.vardefs`, and `JSVarDef.var_name` | their **names** |
| `pc2line_buf`, and `find_line_num(ctx, b, pc, &col)` | pc → line and column: point 1 |

*Prior art:* quickjs-debugger, txiki.js and Frida all do exactly this. None of
the three found another way. **Chosen.**

**C. Change engines** for one that ships a debugger — JerryScript has a remote
one, V8 has the whole Inspector. Gives all eleven without writing a debugger,
and costs the engine the rest of the project is built on: the closed hatches,
the `Decimal` operator patch, the binary size, and the reason QuickJS was picked.
**Refused, written down so it is not proposed twice.**

**D. Record and step backwards** (rr, Replay.io, VS Code's time travel). Not an
alternative: on its own it gives none of the eleven. It is a companion that would
be worth a great deal in an event-driven environment, and not before this.

## Patching the vendor is what this tree already does

`AGENTS.md` has a section called *The two patches in vendor/*:

- **Operators on a `Decimal`** — `quickjs.h` gains `JS_SetArithHandler`, and four
  of the arithmetic slow paths consult it before `ToPrimitive`. It is what makes
  `price * quantity + tax` exact.
- **JSON numbers and the decimal comma** — `json_parse_number` calls `js_atod`
  rather than `strtod`, because on a Spanish desktop `JSON.parse("0.05")`
  answered 0, silently.

With them comes the discipline this third one inherits whole: the marker
`Bintana patch` in the source, a section in `AGENTS.md`, an assertion in
`tests/widgets` that fails if an upgrade drops it, and the written rule to grep
for the marker after every QuickJS upgrade. **Dropping a patch here does not fail
to build** — that is the property all three share and the reason the assertion is
the part that matters.

The design pattern is settled too, by patch 1: a handler on the runtime, a public
typedef, and **an enum of our own so an embedder never depends on quickjs's
opcode numbering** (`js_arith_hook`). `JS_SetDebugHandler` is written the same
way, in the same file, beside it.

**And the split is the one patch 1 demonstrates: the least possible inside
`quickjs.c`, everything else in `runtime/src/bta_debug.c`**, which is the
project's own code and is documented and tested like the rest. Inside the vendor
go only the hook, the accessors to a frame and its variables, and the typedef in
`quickjs.h`.

## How it stops: measured, 2026-09-13

Three techniques, and the choice between them is a number and not an opinion.

1. **A branch per opcode** in the dispatch macro.
2. **Patching the bytecode** — the software breakpoint of every native debugger,
   gdb's `0xCC`: when a breakpoint is armed, the pc for that line is worked out
   from pc2line and the opcode there is replaced, the original kept. Stepping is
   temporary breakpoints on the lines of the function in flight and on its
   return, which is how debuggers without hardware support have always done it.
3. **A slot emitted by the compiler** at every line change, like V8's debug break
   slots. Costs always, a little.

Technique 1 was written, compiled and measured **with the debugger off** against
the unpatched binary, then reverted. A console project, three loops of 3 000 000
turns each, best of five within a run and the lowest of four runs:

| | no hook | hook compiled in, off | |
|---|---|---|---|
| arithmetic in a loop | 474.7 ms | 534.0 ms | **+12.5 %** |
| a call per turn | 746.7 ms | 848.4 ms | **+13.6 %** |
| property reads | 813.8 ms | 947.5 ms | **+16.4 %** |

**Re-measured after the GCC 14+ fix (`2f0aa72`, taken into the fork early):
0 % on the arithmetic loop and about 10 % on property reads.** The table above
was taken on GCC 16 without it, where every `JSValue` built in
`JS_CallInternal` went through the stack, and much of what it charges to the
branch was that. See [`docs/agents/quickjs.md`](../agents/quickjs.md), *The twenty-eight patches in vendor/*.

**Between 12 % and 16 % for a branch that is never taken.** Measured twice, and
the second time is the one above: the first pass compared against a binary built
an hour earlier and came out 11–23 %, a spread that was the machine and not the
patch. Both binaries here were built from the same tree minutes apart, differing
only in whether `BTA_DEBUG_STEP` is in the two dispatch macros, and measured
back to back. It is not the load
from `rt` — that field is in cache — it is the conditional branch sitting in
front of the computed goto's indirect jump, which is the thing the processor's
predictor was getting right.

So **technique 1 is scaffolding and cannot stay**, and technique 2 is what gets
built: zero cost while nothing is armed, because bytecode with no breakpoints in
it is byte for byte today's. Technique 1 is still worth writing first — it is an
afternoon, and it is what technique 2 is then compared against for correctness.
**It stayed in the end, behind a table rather than a branch** -- see
[stage 5](#stage-5-retired-by-a-second-dispatch-table).

## Where the program runs, and how it stops

**In another process**, as in Gambas, Delphi and Lazarus. Running it inside the
IDE — which is what Visual Basic did, and what gave it *edit and continue* —
**cannot work here**: stopping means blocking the interpreter without blocking
the interface, and with one GTK main loop that forces a nested one, which
re-enters the very program that is stopped. So *edit and continue* in Visual
Basic's sense -- the running frame rewritten -- is out, and neither Delphi nor
Gambas nor Lazarus has it either. **The honest half of it is built**: a member
saved while the program runs is put on the running class, so the next call runs
it -- see [Edit and continue, a member at a time](#edit-and-continue-a-member-at-a-time).

Stopping is therefore **blocking the child**, reading commands where it stands.
Its window freezes, which is what every one of them does. Point 4 — pause — falls
out of the same hook: it looks at the channel as the line changes, with no extra
thread.

**A `Task` stops on its own thread, and the window does not freeze** (built
2026-11-05). Each worker's runtime gets the same hook (`bta_debug_worker`,
called before the task's file is compiled), and the stopped thread **owns the
channel**: it takes `channel_lock`, says where it stopped -- with `"thread"`,
the task's class -- and reads the IDE's orders itself, so its locals, an
expression, a step and a hit count are answered in the worker's context while
the main thread keeps running. **One stop at a time**: a thread that stops
while another is stopped waits for the first to be continued, so every order is
about the last stop announced (`testDebuggerTask` arms a main-thread breakpoint
during a worker's stop and sees it said after). What is per thread is per
thread (`BtaThread`: the step mode and depth, whether the debugger is
evaluating, the poll clock); the breakpoint list and its counters are shared
under `breaks_lock`, and a breakpoint's fields are copied out under it so a
condition runs without holding it. **Pause reaches a task**: it is a request
taken by the first thread to reach a new line (`pause_wanted`, exchanged so one
press is one stop), and the main loop reads the channel while the window is
idle (`on_idle_orders`, a watch on stdin) -- before, orders were read only from
the hook, so a press while the window waited for a click never arrived, which
is exactly when a spinning task is paused (`testDebuggerTaskPause`, red
without the watch). **A data breakpoint works on a task's object too**: each
watch remembers its context, and a runtime's values are touched only from its
own thread -- so a watch taken off from another thread (the IDE stopped in the
window) is marked dead, its setter stops nothing, and its owner puts the data
property back at its next stop; and a worker puts every one of its watches
back as it ends, before its runtime goes, since `JS_FreeRuntime` aborts on a
cell held from C (`testDebuggerTaskWatch` ends a task with one armed, and goes
red -- an abort -- without that; `testDebuggerTaskUnwatch` takes one off from
the window). `stopOnThrow` reaches a worker started after it was said, not one
running.

## Edit and continue, a member at a time

**Built 2026-11-06.** A class's method, getter, setter or static, saved while
the program runs under the debugger, is compiled again and put on the running
class; the next call runs the new text. It is HotSwap's bargain (Java) and not
Visual Basic's: nothing already running changes.

**The two halves.** The IDE (`HotSwap.Plan`) compares the text the program was
started with against the text saved: a member is its own lines -- its row in
`Application.Symbols` to the end of the `Scope` that starts there -- and
everything else is the *skeleton*, compared blanked and without blank lines or
indentation. Each changed member is sent as `{"do":"replace","id","class",
"name","kind","text"}` (or `"remove":true`), and the runtime answers
`{"reply":"replace","id","applied"}` or `"applied":false` with `"why"`.

**How the runtime puts it on.** The text is compiled into an *anonymous* class
built on the running class's own parent -- `(function (b) { return class
extends b { … }; })`, called with it -- and the property copied across, a
getter merged with the running setter and the other way round. Measured in
QuickJS first, with the fork's `qjs`: `super` in a method and in a static
reaches the same base; a named class expression bound its own name to the copy,
so `new Calc()` inside the new method made the wrong class, and an anonymous one
leaves the name to the running class; getters and statics come across.

**The limits, each refused with its reason rather than installed to fail:**

| what | why it cannot be taken | who says it |
|---|---|---|
| a call already running, a function already made | they hold the code they were made with | the IDE, when the stopped frame is in a replaced member |
| a field, the constructor, a class's heading, top-level code | a field's initializer ran when each object was made; the constructor *is* the class every object points to; top-level code ran once | the IDE (the skeleton), on the line |
| a private field (`#x`) | a method compiled on another class throws on an object of the running one, whose brand it lacks (measured) | the IDE, and the compile when it is not |
| a name a module keeps to itself | compiled in the global scope, the next call would be a ReferenceError -- found by the member's free names (patch 16) | the runtime |
| a class a module does not export | it cannot be reached by its name | the runtime |
| a text that does not compile | nothing of the file is sent | the IDE (`CheckSource`) |
| a stop inside a `Task` | the class is the window's, on another thread | the runtime |

**Where it is said**: a line in the log per save (*takes …*, *N changes are not
taken*), a row per refusal in Problems on its line (`hotswap:<file>`, cleared
when the run ends), the tab in italics with a tooltip while the program runs an
earlier text, and -- when the program is stopped inside a member just replaced
-- *this call finishes with the code it started with*. A save the program takes
whole becomes what later saves are compared against.

`testDebuggerReplace` drives the runtime half (red without the free-name check:
the method using a module's `RATE` installed and the program broke on the next
call); `tests/ide`'s debug phase the IDE half, in a debugged test run.

## The channel: ours, and minimal

**Decided.** A line-oriented protocol of our own, understood by this IDE, the way
Gambas talks to its own. The alternative is [below](#dap-the-plan-to-evaluate)
and is deliberately not what gets built first.

### What it asks of the runtime — **built**

**One method and one option on `Exec`**, and both are general rather than the
IDE's:

| | |
|---|---|
| `job.Write(text)` | say something to a child. The handle has `ProcessId`, `Running`, `ExitCode`, `TimedOut`, `Stop()` and `Kill()`, and no way to talk to it at all |
| `Exec(argv, { Control: (line) => … }, …)` | a **third stream**, on descriptor 3, for a child that speaks a protocol as well as printing; on Windows the same stream is a named pipe named in `BINTANA_CONTROL_PIPE` |

The third stream is the part worth arguing. stdout is taken: the program being
debugged prints, and that is what the output pane shows. Marking protocol lines
with a prefix would mean a program that prints the prefix breaks the debugger —
rare, silent, and impossible to explain. stderr is taken too, by tracebacks. A
descriptor of its own is the only answer with no failure mode, and `Exec` already
knows how to hand a stream to a callback (`Stderr: "separate"` is the precedent).

*Prior art:* the Language Server Protocol owns a process's stdin and stdout
because its servers print nothing else; gdb/MI the same. Neither is our case.

### The messages

One JSON object per line — the runtime has `JSON`, the IDE parses it with what it
already uses, and a person can read a session out of a log.

From the child, on descriptor 3 (or the named pipe on Windows):

```
{"event":"ready"}
{"event":"stopped","reason":"breakpoint"|"step"|"exception"|"pause",
 "thread":"Sum",            ← only inside a Task: the worker's class
 "frames":[{"name":"Btn_Click","file":"Form1.js","line":42}, …]}
{"event":"log","file":"Form1.js","line":42,"text":"total=3","failed":false}
{"event":"resumed"}
{"event":"exited","code":0}
{"event":"armed","id":7,"file":"Form1.js","line":43,"pending":true}   ← moved
{"event":"refused","id":7,"file":"Form1.js","line":90}  ← nowhere to stop
```

From the IDE, on stdin:

```
{"do":"break","file":"Form1.js","line":42,"id":7}     ← built
{"do":"clear","id":7}                                 ← built
{"do":"continue"}  {"do":"pause"}                     ← built
{"do":"step","kind":"over"|"into"|"out"}              ← built
{"do":"locals","frame":0}                             ← built
   → {"reply":"locals","frame":0,"items":[{"Name":"n","Value":"3","Argument":true,
      "Children":false}, …]}
{"do":"expand","frame":0,"text":"client.address"}     ← built (the values tree)
   → {"reply":"expand","frame":0,"text":…,"items":[{"Name":"city",
      "Value":"\"Rosario\"","Children":false}, …],"more":0}

{"do":"break", … ,"when":"n > 3"}                      ← built
{"do":"break", … ,"log":"\"n=\" + n"}                  ← built (a logpoint: records
                                                        and carries on)
{"do":"break", … ,"hits":">= 5"}                       ← built (`5`/`== 5` the nth
                                                        pass, `>= 5` from it on,
                                                        `% 10` every tenth; counted
                                                        after `when`, and deciding
                                                        for a `log` too)
   ⇠ {"event":"refused","id":7,…,"why":"a hit count is a number, == n, >= n or % n"}
   ⇢ {"event":"stopped","reason":"breakpoint","id":7,"hits":9,"frames":[…]}
   ⇢ {"event":"log",…,"hits":8}
{"do":"hits"}                                          ← built (any time)
   → {"reply":"hits","items":[{"id":7,"hits":12}, …]}
{"do":"eval","frame":0,"text":"this.Ok.Text"}         ← built
   → {"reply":"eval","frame":0,"text":…,"value":"\"ok\"","failed":false,
      "children":false}
{"do":"set","frame":0,"name":"n","text":"4"}           ← built (the value is an
                                                        expression, not a literal)
{"do":"stopOnThrow","value":true}                      ← built
{"do":"watch","id":5,"frame":0,"owner":"client","name":"balance"}  ← built
   → {"reply":"watch","id":5,"text":"client.balance","armed":true}
      (or "armed":false, and a "why")
   ⇢ {"event":"stopped","reason":"watch","id":5,"text":…,"old":"10",
      "new":"7","frames":[…]}                          ← where it was written
{"do":"unwatch","id":5}                                ← built

{"do":"runto","file":"Form1.js","line":88}             ← built (one-shot: it takes
                                                        itself out when reached)
```

**A value comes back as text the child rendered**, and an object is rendered by
what is *in* it — one level, a handful of fields — because `[object Object]` is
what a debugger shows when it has given up, and the question at a breakpoint is
usually *what is in this thing*. **Past one level is the tree**: a value that
has fields says so (`Children`), and `expand` answers them, each rendered the
same way and each saying whether it opens in turn -- up to 200, with the rest
counted in `more`. It is addressed by the **expression** that reaches the
value (`client.address`, `tags[2]`, `row["first name"]`) and evaluated where
the frame stands, exactly like a watch, so the child holds nothing between two
questions and nothing can survive a resume -- the rule the DAP section below
sets for `variables`. The IDE keeps what is open by those expressions and asks
again at each stop. A field is read with the hook held off, since a getter is
JavaScript, and one that throws answers its message with `Failed`.

**A data breakpoint is a field of one object, turned into an accessor pair.**
`watch` evaluates `owner` where the frame stands and redefines `name` -- an own,
configurable data property of what that came to -- as a native getter and
setter sharing a cell with the value; the setter, when the value really changes
(`SameValue`), stops the program **inside the assignment**, so frame 0 is the
function that wrote it and the line is the one being looked for. It is how a
debugger with no hardware watchpoints emulates one in JavaScript, and it costs
nothing per opcode: a program pays only at that field. It is about the object
`client` was when it was armed, not about the text -- re-evaluating the text at
every line would stop on another client the moment the name moved. A getter,
an inherited field, one that cannot be redefined and one already watched are
refused with a sentence. `unwatch`, the IDE going away and the program ending
all put the data property back with its value and its flags; the cells are
held from C, and without the last of those `JS_FreeRuntime` aborts, which
`testDebuggerWatch` asserts by ending a run with one still armed. The
debugger's own writes (`set`, an immediate) do not stop it.

**An expression that throws answers its message** and leaves no exception
behind. A debugger asking a question must never leave one for the program to
find, and a broken condition does **not** stop — a breakpoint whose test cannot
be answered should be a line in the log, not a stop on every pass.

**A verb this build does not have is ignored and not refused**, which is what
lets a newer IDE talk to an older runtime at all. What it must never do is
*accept* one and do nothing: `stopOnThrow` was written that way for an hour --
the field was set and nothing ever read it -- and taking it back out was the
fix. A verb appears in `bta_debug.c` when it works and not before.

Two rules that keep it honest. **The frames are the child's own numbering**, so
`frame` means the same thing in every message about one stop. And **a value is
sent as text the child rendered**, never as JSON of the object: a live object is
not serialisable in general, and a debugger that could not show one would be
useless exactly where it matters. Expanding is `expand` against a path.

## Staging

| | what lands | of the eleven | |
|---|---|---|---|
| **1** | `JS_SetDebugHandler` in the vendor (technique 1), `bta_debug.c` with the channel and the stack, `bintana --debug`, breakpoints in the gutter through `SourceEditor.Mark(line, "Bookmark")`, a *Debug* page on `ConsoleBox`, Continue, Pause and Stop | 1, 4, 6, 11 | **built** |
| **2** | step over / into / out, standing in a frame, and locals/arguments/`this` by name off `vardefs` | 5, 6, 7 | **built** |
| **3** | an object shown by what is in it, watches, the immediate window, changing a value | 8–10 | **built** |
| **4** | conditional breakpoints and logpoints — the condition is evaluated in the frame and only for the breakpoint that matched, and a `log` records an expression without stopping | 2 | **built** |
| **6** | stopping where a throw happens, with the frame that built it still alive | 3 (see below) | **built** |
| **5** | technique 2, the bytecode patch, measured against the same benchmark | — | **retired**: a second dispatch table bought back the cost |

Three things stages 3, 4 and 6 turned out to need, none of them foreseen here:

- **A direct eval is not enough to read a frame.** It is the eval that sees an
  enclosing scope, and it was the first way this worked — but QuickJS compiles
  one against a lexical scope index the *compiler* wrote into each `OP_eval`,
  and there is no such number for an arbitrary pc. Without one, arguments and
  `var`s are in scope and a `let` or a `const` is not, which in this language is
  most of what there is to read. `JS_DebugEval` wraps the expression in a
  function of the frame's own names and calls it with the frame's own values,
  so **what the immediate box can name is exactly what the values panel shows**.
- **The stack does not begin where the runtime's does.** A throw is reported
  from inside `Error`'s own constructor, which is a native frame with no line
  and no locals. Frame 0 is the topmost frame *running code*, and skipping them
  in one place is what keeps `frame: 1` meaning the same frame to the
  backtrace, to `locals` and to `eval`.
- **Point 3 is *every* throw and not only the uncaught ones.** Whether something
  above will catch it is not a question the engine can answer at the moment it
  is raised, so what is offered is a switch — which is what stopping on a throw
  is used for anyway: catching the one that should not be happening. Stopping at
  the `catch` instead would be useless, since by then the frames that built the
  failure are gone.

Two things stage 1 needed that this document did not foresee, both found by
running it:

- **A line with no pc2line entry of its own cannot stop.** QuickJS emits one
  where the line *changes*, so two statements it runs together share one and
  `let total = 0;` right under `function Main() {` has none. A breakpoint there
  armed and never fired, silently. `JS_DebugLines` reads the whole map out of a
  compiled file, the breakpoint is **moved to the next line that exists**, and
  the IDE is told where it went — which is what every editor does with a click
  on a blank line, and it is why a file is compiled and run in two steps under
  `--debug`.
- **Moving a breakpoint is per *function*, and was per *file*.** The set of
  lines was the whole file's, so a breakpoint on a method's closing brace
  moved into the next one -- often onto its `function b() {`, which is a line
  of `b`. The bytecode cannot say where a function ends (the closing brace has
  no opcode), the parser can: fork patch 9 reports every function as a
  `JS_SYMBOL_SCOPE` with its first and last line, and `bta_compile` collects
  them under `--debug` (`bta_debug_compile_begin`/`_end`, a stack because a
  module compiles its imports inside its own compile, `_retry` because a failed
  script parse leaves spans cut short). A line past the last of its function
  that can stop goes *back* to that last one -- for a one-statement function,
  the line it is declared on, which is its own first line; an empty one stops
  there when it is called. A blank line *between* functions still moves
  forward. And a breakpoint with nowhere to go is said (`refused`) instead of
  dropped, so the IDE takes the mark off -- it used to stay beside a line that
  would never stop. `testDebuggerBraces` holds all four.
- **`this` is a local of a derived class's method.** QuickJS keeps it in a
  variable of that name -- it is in its dead zone until `super()` -- and
  `JS_DebugLocals` reports the frame's own `this` beside it, so every method of
  an `extends` class listed `this, this`. `say_locals` keeps the first and drops
  a second row of that name only; two `let x` in two blocks are two variables.
  `testDebuggerThis` holds it.
- **"Have we left this line?" is a question about a frame, not about the
  program.** A single "last line seen" stopped a breakpoint inside a function
  called three times from firing more than once, and then made a line that
  contained a call stop twice — once going in and again coming back.
  `JSStackFrame` grew a `debug_line` of its own; the memory belongs to the frame
  because the question does.

## Stage 5, retired by a second dispatch table

Stage 5 was about what the hook **costs** and not about what the debugger does,
and the cost it was meant to buy back is gone without it (2026-10-29). With
computed goto, `JS_CallInternal` now jumps through one of two tables chosen once
at entry: the ordinary `dispatch_table` when no handler is installed, with no
check in front of the jump, and a `debug_table` whose every entry is one
trampoline -- call the handler with the opcode's pc, then jump where the
ordinary table would have. It is the third commit of patch 4 and stage 1 of
[`interpreter-plan.md`](interpreter-plan.md), which has the numbers: **the
ordinary road 9 to 13 % faster**, the debugger's road 1.5 % slower, which is one
indirect jump next to a C call per opcode.

**Choosing at entry is enough because the handler is a constant of the
process**: `bta_debug_start` installs it before a line of the project runs and
nothing removes it (detaching disarms the breakpoints, not the handler). An
*attach* to a program already running would break that, and the table would
then have to be read again at a call and on a backward jump -- the comment
beside the macro says so.

**The bytecode patch is not built and no longer has a reason to be.** What it
would still buy is the one thing a line cannot tell apart, a loop written on one
line, which wants the pc rather than the line; that is a question about what
the debugger *does*, and it waits for somebody to ask it.

### What the debugger costs while it is attached

Measured the same day, on the way: **a loop under the IDE with nothing armed ran
30 times slower than without the debugger** (a three-line loop body, 300 000
turns: 14 against 428 ms, `RelWithDebInfo`). Not the dispatch -- the hook.
Per opcode, `JS_DebugPosition` ran `find_line_num`, which decodes pc2line from
the start of the function every time; and per new line `on_step` asked the
channel with a `poll`, walked the whole stack for its depth and made a string of
the file name, for a line that could not stop. Now:

- the frame keeps the pcs of the line it was last found on
  (`debug_pc_lo`/`debug_pc_hi`, beside `debug_line`) -- the whole run of
  pc2line entries on that line, since QuickJS writes one per expression for
  the column -- and the table is decoded only when the pc leaves it;
- **the trampoline makes that comparison itself** and calls the handler only
  outside the range, so inside a line no C call is made at all;
- the channel is asked at most every 5 ms (`POLL_EVERY_US`), not at every line;
- the depth and the file are worked out only when the line can stop: a step
  is in progress, the channel is due, or something is armed on that line
  number in some file (`break_on_line`).

The first two are the fourth to sixth commits of patch 4, the last two
`bta_debug.c`. Each step, the same two loops (`RelWithDebInfo`, one pinned core):

| | three-line loop | one-line loop (arithmetic / call / properties) |
|---|---|---|
| no debugger | 13 ms | 60 / 96 / 95 ms |
| attached, before | 428 | 940 / 1673 / 1320 |
| one entry kept per frame, the channel every 5 ms | 101 | 474 / 634 / 621 |
| the trampoline compares the range | 78 | 372 / 502 / 478 |
| the range is the whole line | 69 | 110 / 219 / 152 |
| the function's line table decoded once | **47-50** | **109 / 202 / 151** |

**What is left** is one handler call per new line -- a binary search of the
function's table, kept on it since the seventh commit -- and `on_step`'s own
work for a line: the clock, and `break_on_line`. The one-line loops do not
change line, so the table did nothing for them; what they pay is a call per
function call, where a new frame has no line yet. Two to four times the plain
run.

**What threads added (2026-11-05)**, on the same per-line path: the step mode
and the evaluating flag became thread-local, and `break_on_line` reads a list
another thread may change. A lock taken at every line cost 8% of a tight loop
with a breakpoint armed elsewhere (`Debug`); taken only when a worker is alive
-- the list is changed only by the channel's owner, and a worker becomes one
only after a round trip to the IDE -- and with `here.ctx` written past the
cheap return, it is about 3% (`RelWithDebInfo`, three million turns of a
two-line body, five runs interleaved with the binary before: median 341 against
352 ms).

## What it costs outside the code

Documentation is part of the change here, not after it. A third entry in
*The two patches in vendor/* in `AGENTS.md` — which becomes *three* — saying what
breaks if an upgrade drops it. A row for `Write` and for `Control` in
[`runtime-api.md`](https://github.com/getbintana/bintana-docs/blob/main/docs/runtime-api.md), [`llm/library.md`](https://github.com/getbintana/bintana-docs/blob/main/docs/llm/library.md) and
[`reference/globals/Exec.md`](https://github.com/getbintana/bintana-docs/blob/main/docs/reference/globals/Exec.md), which `tests/api.sh`
demands. A *Debugging* section in [`ide.md`](https://github.com/getbintana/bintana-docs/blob/main/docs/ide.md), and a paragraph in the
README. And an assertion in `tests/widgets` that fails when the patch is gone,
alongside the two that already do.

## DAP: the plan to evaluate

The Debug Adapter Protocol is what VS Code speaks and what quickjs-debugger
implements. It is **not** what gets built first, and it is written down here so
that picking it up is a decision rather than a rewrite.

**What it would buy.** VS Code, and every editor that speaks DAP, would debug
Bintana with nobody writing an editor plugin. If *competitive* includes the
person who is not going to leave their editor, that is the whole of the point —
and it is the one thing our own protocol can never grow into by accident.

**What it would cost.** DAP is JSON-RPC with a header framing, a capabilities
handshake, and a wide surface: `initialize`, `launch`/`attach`,
`setBreakpoints`, `setExceptionBreakpoints`, `stackTrace`, `scopes`,
`variables`, `evaluate`, `continue`, `next`, `stepIn`, `stepOut`,
`setVariable`, plus the `stopped`/`continued`/`terminated` events. Most of it
maps onto the messages above almost one to one, which is the observation that
makes this cheap to evaluate later and expensive to guess at now.

**The three things to decide when it is evaluated**, none of which needs
deciding today:

1. **Where the adapter lives.** Outside, as a small translator process speaking
   DAP on one side and our lines on the other — which keeps the runtime's
   surface unchanged and is how most languages ship one. Or inside, as a second
   dialect of `bta_debug.c`, which is less to install and more to maintain.
   *The translator is the likely answer*, and the reason to keep our protocol
   close to DAP's shape is precisely that it makes one thin.
2. **`variables` and its reference handles.** DAP addresses a nested value by an
   integer handle the adapter hands out and the client asks back. Ours addresses
   it by a path. Whichever this ends up doing, **the child must not hold handles
   across a resume** — they are meaningless once the program has moved, and a
   debugger that shows a stale object is worse than one that shows nothing.
3. **`attach`, which we do not have.** Everything above is `launch`: the IDE
   starts the program. Attaching to one already running needs a channel that
   exists before the debugger does — a socket, or a signal that opens one — and
   that is a runtime capability of its own, not a protocol question.

**What would make it worth doing.** Not this document's argument; a caller. The
same test every other deferral in this tree is held to: somebody who wants to
debug a Bintana program from an editor that is not this one. Until then it is a
plan with its foundations poured, which is a better position than a half-built
adapter waiting for a plan.
