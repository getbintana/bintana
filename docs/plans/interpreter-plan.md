# The interpreter: what is left to make faster, and in what order

**Stages 0 and 1 done** (2026-10-29); **stage 2 does not go ahead**: the gate in stage 0 measured property access at half a percent of a real workload. The cheap half is done: the GCC 14+ fix
(`2f0aa72`, two to three times faster), the release builds optimised
(`RelWithDebInfo`), and the eleventh and twelfth fork patches (`string2`
34.8 -> 3.9 s, `string1` 10.3 -> 5.5 s). `tests/bench` went **65.5 -> 30.0 s**
over Gambas's eight programs. What is left is not a function to fix: `perf`
says it is the interpreter loop, the size of a value and property lookup with
no inline caches ([`docs/agents/profiling.md`](../agents/profiling.md), *Profiling the interpreter*). This plan is the
order to attack that in, and -- first -- the measurement that decides whether
to attack it at all.

## Where the numbers stand

`RelWithDebInfo`, best of three, this machine, pinned to one core
(`taskset -c 2`), load average 2.2, 2026-10-29. *Before* is after patch 12,
*after* is with stage 1; the two were run back to back.

| program | what it is | before, ms | after, ms | | what `perf` says |
|---|---|---|---|---|---|
| `btree` | allocation, `this.left` | 3978 | 3676 | -8 % | `find_own_property`, `JS_SetPropertyInternal2`, the arena |
| `mandelbrot` | floating point | 2124 | 1951 | -8 % | beats CPython |
| `nbody` | objects of numbers | 1799 | 1630 | -9 % | beats CPython |
| `polynom` | an array of doubles | 7045 | 6274 | -11 % | 90 % `JS_CallInternal`, spread over every opcode |
| `primes` | an 80 MB array | 4733 | 4576 | -3 % | 27 % `set_value`: cache misses on 16-byte values |
| `sort` | compares and swaps | 2749 | 2430 | -12 % | 90 % `JS_CallInternal` |
| `string1` | `replaceAll` on a growing string | 5763 | 5904 | noise | copying, which `memcpy` already does |
| `string2` | 26 million appends | 4164 | 4298 | noise | linear since patch 11 |
| | **in all** | 32355 | 30739 | -5 % | |

The spreads `bench.sh` printed were 8-341 ms; the two string programs spend
their time in the C library, not the loop, and moved within theirs.

**A later run, 2026-11-12, on the tree with the console host:** `RelWithDebInfo`
(`build-rwd`), `taskset -c 2`, load average 4.4, best of three: **28.9 s in
all** (26.6 s unpinned on the same loaded machine). The same tree in Debug:
95.0 s. No program moved outside its spread, and the stage 2 gate is unchanged.

**Stage 0 is done**: this table is its first step, and the split of three real
workloads below is the rest -- which closes the gate on stage 2.

## Stage 0: is the interpreter what a Bintana program waits for?

The bench is Gambas's programs, and none of them is a Bintana program. What
this runtime runs is forms: a `.form` loaded, handlers dispatched, a property
grid rebuilt, the IDE's own 110 KB `MainForm.js`. **If that time is in GTK,
no interpreter work below is worth its risk**, and the plan ends here with the
number that ended it.

1. **Done 2026-10-29.** Fill the table above (`BINTANA=build-rwd/bintana ./tests/bench.sh`, with
   `uptime` checked first -- a browser tab at 99 % moved the whole bench from
   30 to 39 s once).
2. `perf record -e cpu_core/cycles/u` over three real workloads, each against a
   `RelWithDebInfo` build: the IDE starting on `examples/clients`, the
   `tests/ide` prefix up to `designer`, and `tests/widgets`. Report the share
   of `JS_CallInternal` and its callees against GTK, Pango and cairo.
3. Write the split here. **The gate**: stage 2 goes ahead only if property
   access (`find_own_property` and the `JS_*PropertyInternal*` family) is a
   visible share of a real workload, not only of `btree`.

### The split, measured 2026-10-29 -- and the gate is not passed

`perf record -e cpu_core/cycles/u` (flat: `-g` is refused at
`perf_event_paranoid` 2 and a flat profile answers this), `RelWithDebInfo`,
stage 1 in. "Compiling" is the parser, the scope resolver and the atom table;
"executing" is `JS_CallInternal` and the property functions.

| workload | samples | `bintana` in all | compiling | executing | property access | the rest |
|---|---|---|---|---|---|---|
| the IDE starting on a copy of `examples/clients`, 25 s | 2K | 16.8 % | 8.5 % | 2.2 % | ~0 % | GL (llvmpipe) 19 %, `ld.so` 11 %, libc 13 %, GTK 8 % |
| `tests/ide` up to `designer` | 16K | 7.3 % | 1.7 % | 2.3 % | 0.5 % | GTK 33 % (CSS selector matching the first two symbols), GObject 17 %, GLib 15 % |
| `tests/widgets`, its own process | 71K in all | -- | -- | 11.6 % | 0.6 % | the interpreter share is the fork patches' assertions, which run tight loops on purpose |

**Property access is half a percent of a real workload**, so stage 2 does not go
ahead: days of work where a mistake answers a wrong value, to buy back at most
that. What a Bintana program waits for is GTK -- the designer's time is CSS
selector matching and GObject's type checks (most of the CSS half was the
runtime reloading its sheet for a value a control already had, fixed:
`profiling.md`) -- and, at start-up, **compiling**, which is half of what the
IDE spends in its own binary while it opens.

**Half of a small share, and a bytecode cache is not worth it** (measured
2026-10-30, the IDE opening a copy of `examples/clients` on Xvfb,
`RelWithDebInfo`, call graphs). The window is up in about 480 ms on about
1100 million cycles, and `bta_compile` is **10 %** of them -- some 25-30 ms.
The rest, on the main thread: drawing the first frame (13.5 %, GL in software
on Xvfb), the dynamic linker relocating the libraries (10.5 %), building the
forms (7.7 %), the handlers that run at open (8 %). A cache of compiled
bytecode on disk would win at most the 25-30 ms, less the reading, at the
price of invalidation, a directory of files and a format tied to the engine's
version. [`bundle-plan.md`](bundle-plan.md) serialises bytecode for another
reason (handing over an application without its sources), and speed is not
one it can claim. **Reconsider when** a project's own compile is a visible
share of its start-up -- measure `bta_compile`'s inclusive share as above.

**The prelude is another matter, and it is built in now** (2026-12-23). That
measure was of one start of the IDE, and a `Task` compiles `rad.js` every time:
8 ms of the 11.5 an empty one lasted. Compiled by the build and loaded from the
binary, it lasts 3.6, with none of that price: no directory, and nothing to
invalidate, since the engine that reads it is the one that wrote it.

Two things that read wrong and are not: `tests/widgets` under `perf` is mostly
two children -- a debugged one spinning on `Date.now` while it waits to be
paused (`DebuggerOrders`), and `ld.so` from the dozens of children the suite
starts -- so read it per process (`perf report --sort pid`, then `--pid`).

Stage 1 does not wait for the gate: it is small, measured already, and costs
nothing a program can see.

## Stage 1: the debugger's check out of the loop -- **built**

**Built 2026-10-29**, as the third commit of patch 4 (not a nineteenth patch: it
changes how patch 4's hook is reached, not what the fork offers). Patch 4 had
put `if (unlikely(rt->debug_handler))` before every opcode (`BTA_DEBUG_STEP` in
the `SWITCH` macro).

**The shape**: with `DIRECT_DISPATCH` the loop jumps through
`dispatch_table[256]`. A second table, `debug_table`, has every entry pointing
at one trampoline label -- call the hook with `pc - 1`, then
`goto *dispatch_table[opcode]` -- and a local `table` is chosen once at the top
of `JS_CallInternal` from `rt->debug_handler`. The plain road has no check at
all; the debug road pays one extra indirect jump.

**Why choosing at entry is enough**: `bta_debug.c` installs the handler once,
before the first line runs, and never removes it (detaching disarms the
breakpoints, not the handler). So the handler is a constant of the process,
and a frame cannot start under one table and need the other. **That invariant
is written beside the code**, because a future *attach to a running program*
breaks it -- and then the table has to be re-read on a backward jump and at a
call. The `switch` spelling (`!DIRECT_DISPATCH`, MSVC's) keeps the branch;
MinGW has computed goto, so no platform this tree ships loses anything.

**Measured**, `RelWithDebInfo`, the binary before against after, built from the
same tree, interleaved four times on one pinned core (`taskset -c 2`), best of
five per run, 3 000 000 turns. The spread between runs was 1-2 ms:

| loop | before | after | |
|---|---|---|---|
| arithmetic | 71-72 ms | 62-63 ms | **-13 %** |
| a call per turn | 105-106 ms | 96-97 ms | **-9 %** |
| three property reads | 108-109 ms | 98-100 ms | **-9 %** |
| the same, under `--debug`, nothing armed | 938-944 / 1667-1676 / 1314-1320 | 958-965 / 1674-1679 / 1330-1340 | +1.5 % |

Arithmetic gained more than the 0 % patch 4's note predicted: that note
measured the hook compiled out against compiled in, on another day; why the
branch cost the integer loop this time was not looked into.

**No assertion holds it, on purpose.** The patch rule asks for one that goes
red when the patch is dropped, and the only thing dropping it changes is a
clock: both roads exist before the patch and after it, the debugger's tests
pass on both (they exercise the trampoline, which is the half that can be
*wrong*), and a 10 % ratio between two children is inside what a loaded machine
moves (a browser tab once moved the bench 30 %). The table above is the record.

**Measuring it found the bigger cost, on the debugger's side**: under the IDE,
nothing armed, a loop ran 13 to 30 times slower than without a debugger --
the hook decoded pc2line from the start of the function per opcode and polled
the channel per line. That is fixed too (the fourth commit of patch 4 and
`bta_debug.c`), with the numbers in
[`debug-plan.md`](debug-plan.md#what-the-debugger-costs-while-it-is-attached).

Stage 5 of `debug-plan.md` (the bytecode patch) is retired by this.

## Stage 2: inline caches for `get_field` and `put_field` -- only past the gate

QuickJS looks a property up through the object's shape: a hash of the atom,
then a chain (`find_own_property1`, `quickjs.c` ~6904). There is no cache per
call site, so `this.left` in a loop hashes every time, and `new TreeNode(l, r)`
walks two shape transitions per object.

**Upstream already tried this and took it out, which is the first thing to
read.** quickjs-ng carried *polymorphic* inline caches from v0.9.0
(`6b78c7f`, 2023-11) and removed them before v0.17.0 (`7de6d46`, 2025-02,
486 lines): *"a mixed bag: sometimes faster, sometimes slower, always more
memory hungry ... better to remove the current implementation and start
afresh"* (quickjs-ng#876). `763076d` says the original had what its author
"strongly suspects are bugs". So this stage starts with:

1. `git show 7de6d46` in the fork, and #876 read whole: which benchmarks got
   slower, why, and what the suspected bugs were.
2. A design that answers each of them. What the removed one did and this one
   should not: a ring of four entries plus a hash per function (the memory),
   and three new opcodes that had to be kept out of serialised bytecode
   (`c7ca3fe`) -- which matters here because `bundle-plan.md` serialises
   bytecode.

**The candidate shape**, to be argued against what step 1 finds:

- **Monomorphic only**: one `{shape, index}` per site. A site that sees a
  second shape goes back to the hash lookup and stays there (*megamorphic*);
  no ring. Most sites in form code see one class.
- **The cache holds a reference on the shape** (or is cleared when the shape
  is freed). A raw shape pointer is an ABA bug: the shape is freed, another is
  allocated at the same address, and the cache answers an index from a
  different layout -- a wrong property read, not a crash, and ASan will not see
  it, because shapes come from the arena (the `JSValue` note in [`docs/agents/quickjs.md`](../agents/quickjs.md)).
- **`put_field` caches the transition**: `{old shape, new shape, index}`, so a
  constructor that adds `left` then `right` reuses both transitions. This is
  the half `btree` is made of.
- **Own properties first.** A method found on the prototype (`this.check()`)
  needs the holder's shape *and* every shape between to be unchanged; that is
  a second step, taken only if the first pays.
- Where the slots live: an array on the `JSFunctionBytecode`, indexed by an
  operand the compiler assigns -- not new opcodes, so serialised bytecode does
  not change shape.

**What decides it**, written before the code so the code cannot move it:

- `btree` and a property-read microbenchmark faster by a margin well past the
  spread; **no program in the bench slower than its spread**;
- the IDE's resident memory after opening `examples/clients` not up by more
  than a few percent (measured with `/proc/<pid>/status`);
- the fork's own tests and `tests/run.sh` green, `tests/asan.sh` clean, and a
  test in the fork that reads a property through a shape that was freed and
  reallocated -- the ABA case, which no ordinary test will hit;
- a clock-free assertion in `tests/widgets` on the ratio trick: the same read
  at a site that sees one shape against a site that sees many. Without caches
  they cost the same; with them the first is faster.

If it fails any of those, it is written down here as measured and dropped, as
upstream did. **It is days of work in the part of the engine where a mistake
answers the wrong value**, which is why it comes last and behind a gate.

## Measured and not worth doing

Recorded so they are not tried again:

- **Globals into locals.** Every Bintana program is globals; a global costs
  5-10 % over a local (a call 514 against 477 ms over 1e7, a `const` 292
  against 271, `new` no difference).
- **`-O3`.** Moves `string1` 24 % one way and `nbody` 12 % the other, nothing
  else. The packages stay `RelWithDebInfo`.
- **Raising `JS_STRING_ROPE_SHORT_LEN`.** Divides the quadratic term of the old
  append by sixteen and keeps it; patch 11 is the fix.

## Not on the table

- **A smaller `JSValue` (NaN-boxing on 64-bit).** It is what `primes` wants,
  and QuickJS only boxes that way on 32-bit; every line of the engine and
  every rebase would carry it. `BtaValue` already has room for either size
  (`G_STATIC_ASSERT` in the plugin loader), so the runtime is not what stops it.
- **A JIT, or another engine.** Out of proportion to an interpreter that already
  beats CPython on floating point and is within a small factor elsewhere.

## Order, and what each stage costs

| stage | what | size | risk | waits for |
|---|---|---|---|---|
| 0 | the table, and `perf` over real workloads | an afternoon | none | **done** 2026-10-29 |
| 1 | a second dispatch table for the debugger | a day | low: one macro, and the debugger's tests | **built** 2026-10-29 |
| 2 | monomorphic inline caches, own properties | days | high: wrong values, not crashes | **not going ahead**: the gate measured 0.5 % |
| 2b | the prototype half | days | high | stage 2 paying |

Each fork change follows the rule the twelve patches follow: one commit in
`../bintana-quickjs` on `bintana`, a row in its `BINTANA.md`, a section in
`docs/agents/quickjs.md`'s *The patches in vendor/*, an assertion in `tests/widgets` that
goes red without it, and the rebase onto v0.18.0 already done (`876442b`,
`c359cac` were the two changes under the patches) -- a cache written against
v0.18.0's property code is the patch most likely to conflict with the next
rebase.
