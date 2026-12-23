# Tables

The traps and decisions of this area, each with what it cost and the rule it left. [`AGENTS.md`](../../AGENTS.md) states the rules that apply to every change; this file is the evidence behind them and the detail that only matters here.

## Tables

- **A `GListStore` append raises `items-changed`, and GTK's item manager walks
  the list for each one -- so `Add` in a loop is quadratic.** 10 000 rows took
  0.65 s, 20 000 2.3 s and 40 000 17.4 s (D3 of the October audit), and filling
  a table from a query is exactly that loop. **`AddRows(rows)`** builds every
  row first and hands them over in one `g_list_store_splice`: 40 000 rows in
  42 ms and one change to the view. It is refused on a tree, whose rows are
  nodes with keys, and a refusal adds none of them -- nothing reaches the store
  until every row came through its conversion.
- **`Clear()` is the way out of every mode, on-demand included.** It reset a
  tree to flat but left a table answering `Data` with its `Count`, so
  `Add(values, { Key })` refused with *Clear() it first* and `Clear()` could not
  satisfy it. And a `Data` answer whose `Text` or `Icon` failed to convert left
  the exception pending inside a bind -- reported now like a `Data` that throws,
  with `null` meaning no icon rather than the icon named `null`.
- **A cell setter reaches a declared column or a cell the row holds, and no
  further** (`table_cell_reachable`). There was no ceiling: `SetCell(0, 2e9, …)`
  grew the row to two thousand million empty strings until the process died,
  `SetIcon` the same with a 16 GB pointer array, and a swapped
  `SetCell(column, row, …)` wrote a cell no column shows without a word.
  *The declared columns* alone would have been the wrong rule: a row may carry
  values past them (an id riding along, given back by `Row`), so the reach is
  `max(columns, the row's cells)`, plus one for `SetCell`, which is how such a
  value is added after `Add`. The refusal names the two numbers. **Do not put
  the old code back with `2e9` in the test** to watch it go red: it allocates
  until the machine swaps -- 50 shows the same failure (2026-11-16).
- **`CellEdit` read everything after the handler it had just called, and the
  row index was never there.** `on_cell_edited` passed `row->index`, which only
  `bta_table_model_item` ever writes -- so in a flat table built with `Add`
  every real edit reported and redrew **row 0**, and the suite could not see it
  because it only ever raised the event with `Emit("CellEdit", 0, ...)`. And a
  handler that called `Clear`, `RemoveRow` or `SetCell` unbound or rebound the
  label synchronously, freeing the row, `bta-edit-old` and the label's buffer
  the code went on to read. The index is asked of the store now, before and
  after; the row, the label and the table's wrapper are held and both texts
  copied across the emit. It is `table_report_edit` now, which every editor
  kind goes through, and `EditCell`/`EndEdit` drive it from the suite
  (`TableEditors`); see *A table cell's editors*.
- **A filter puts two numberings in one table, and they are crossed at the edge
  with JavaScript and nowhere else.** `Filter(row)` hides rows through a
  `GtkFilterListModel` between the store and the selection, so the selection's
  positions are of what is *shown* while the program's indices -- `Index`,
  `Selection`, `Select`, `Cell`, every event -- are of what is *held*, the
  promise `RowList.Filter` already made. Two functions cross
  (`table_row_to_view`, `table_view_to_row`), identity while nothing is hidden;
  `table_position_of` answers a position **of the view**, which is what its
  comment always said, and the events were already safe -- they name a row
  through the row object (`table_address`), never through a position.
  **JavaScript is not asked from the filter's match function**: GTK calls that
  whenever it likes, and `Filter` is a handler. The answers live in a set of
  hidden rows that the match function only looks up; the store's
  `items-changed` asks about the rows that arrived -- **connected before the
  filter model exists**, since handlers run in the order they were connected,
  so new rows are answered before the model looks them up -- and `Refilter()`
  asks every row. **A removal rebuilds the answers** from the rows that are
  left, since the signal does not hand back the objects that went: a pointer
  that is gone cannot answer for a new row that reuses its address, and the set
  cannot grow with rows nobody can see. `testTableFilter` holds both numberings,
  a sort, a removal and GTK's own `activate`, and goes red with the crossing
  turned off. A tree and a table answering `Data` refuse `Refilter()`, the line
  the sort draws.
- **A table sorts the text it shows, so the order has to know about numbers
  without knowing the format.** `SortBy` compared cells with `g_utf8_collate`,
  and every column of numbers came out `10, 100, 9`. A per-column type was the
  obvious fix and the wrong one: the cell holds display text, which may be
  `1.234,56`, and parsing it would be guessing a format. So the default is
  **natural order** (`g_utf8_collate_key_for_filename`: the locale's collation
  with digit runs compared as numbers, one key per row computed once, not per
  comparison), and `SortBy(col, asc, compare)` hands the two cells' text to the
  program for what natural order reads wrongly -- a minus sign, grouped
  thousands, a day-first date. **It is stable now**, by a tie broken on the
  position the row had, because `g_list_store_sort` promised nothing about equal
  rows and a second sort could shuffle the first; the rows go back in with one
  `g_list_store_splice`. A comparator that throws or answers no number abandons
  the sort with the store untouched -- in a tree, the levels already sorted stay
  sorted, since each is its own store.
  **And where the minus lands is glib's answer, not the table's**: `-5` sorts
  first under glib 2.88 (Fedora 44) and last under the runner's 2.80, so a
  test that stripped it with `.replace("-5,", "")` passed on Fedora and failed there
  -- green locally, red on `no-xml`, `no-unix-print` and `no-vte`, which are the
  only jobs that run a full suite against that older library.
  The test filters the minus row wherever it lands now; asserting its position
  would be asserting a library version.
- **`GtkColumnView` cannot hide its heading row**, and that fact decides a design
  question rather than being a detail of one. `set_show_row_separators` and
  `set_show_column_separators` are what can be turned off; `set_header_factory`
  is for *section* headings. So a hierarchy with no headings is not expressible
  in a column view, which is why `TreeView` is not "a `TableView` with one
  column" and why the tree mode went into the table rather than columns going
  into the tree. Check what a widget can turn *off* before designing on the
  assumption that it can.
- **A `GtkColumnView`'s heading is the one surface of a widget here that raises
  no pointer event, and GTK is why.** Its title gesture claims the press
  (`click_pressed_cb` in `gtkcolumnviewtitle.c`) before the bubble phase runs,
  so the `MouseDown` a control reports never arrives on a heading -- measured,
  and the reason `TableView.HeaderClick(column, button, ctrl, shift)` exists.
  The runtime's own gesture is in the **capture** phase (which runs first) and
  **does not claim**, because claiming is what would stop GTK from sorting on
  the primary release and from presenting the column's `header-menu` model on
  the secondary one -- the model is installed at the press, GTK shows it at the
  release. Two facts of GTK's own structure are load-bearing and commented
  where they are read: the heading row is the view's **first child** and its
  titles are children **in column order** (hidden columns are not children), so
  a child's index is the column's -- checked in 4.10 and 4.22, no public
  accessor for either. **`Columns[i].Visible` made that false**, and the walk
  over the titles had to change with it: it counts the titles that are there
  and asks which column each one is, through the columns that are shown.
  Measured by hand on an `Xvfb` with a real pointer: three columns with the
  middle one hidden, the click on the third title reports column **2** and not
  1, and the second title is not on the screen at all -- with the middle one
  shown, the same click at the same place reports column 1. **The suite cannot
  make this**: there is no synthetic pointer, so it belongs to the by-hand
  list, and what the suite holds is the declaration and the refusal
  (`TableColumnVisible`).
  **And the menu is built for each click**, because an item has to know which
  column it was opened over: the wrappers on the form are replaced with it, so
  `this.MnuHide.Enabled = false` set from code does not survive the next right
  click. Context belongs in the event's answer (`{ enabled: … }`), which is the
  same rule `Sort` already states for sorting.

## The old model outlives the swap

`table_use_model` can run **inside** the model it replaces: `Clear()` leaves a
tree or an on-demand table by swapping it, and a `Select` handler that clears is
a drill-down, called from GTK's own `select_item`. The view held the last
reference, so GTK went on to notify on freed memory and one click ended the
program. The old selection is held to the next turn of the loop -- and
**emptied** (`set_model(NULL)`) as soon as the view lets go, since a tree model
that stays connected asks a flat row for its children (2026-12-23).

## A link in a TableView cell

`Columns[].Link: true` makes a column's cells `GtkLabel`s holding a markup link
(`<a href>`), **not** `GtkLinkButton`s: the label keeps `Alignment` and the
ellipsis, and GTK already gives a link in a label the underline, the pointer, the
focus stop and Enter. Its default `activate-link` hands the address to the
desktop. The address is the cell's text; `SetUri` (held rows) and `Uri` in
`Data`'s answer replace it, and there **an empty `Uri` is "not a link" while an
absent one is "the text"** -- two answers, not one. `CellLink(row, column, uri)`
is raised first and `false` refuses, which is `CellEdit`'s veto; the answer to
GTK is inverted, because TRUE from `activate-link` means *handled, do not open*.
`Link` and `Editable` on one column are refused at declaration. The row is read
and the arguments built before the emit, since a handler may empty the table and
unbind the label under it. Measured with a real pointer on an `Xvfb`: the click
reaches `CellLink` with the right arguments; `tests/widgets` holds the
declaration, `SetUri` and the event's contract, and **whether the desktop then
opens the address is by hand** -- the suite must never launch a browser. The
designer's column dialog offers it as a *Cell* kind beside the editors (see
*A table cell's editors*).
**The probe killed the user's window manager**: clean up a hand-driven `Xvfb`
and its window manager by the PIDs you started (`$!`), never `pkill` by the
window manager's name -- it matches the desktop's own.

## A table cell's editors

`Columns[].Editor` is a kind with options -- `Text`, `Number` (`Min`, `Max`,
`Step`, `Decimals`), `Date`, `Check` (`ActiveText`, `InactiveText`), `Combo`
(`Items`), `Custom` -- read by `ed_spec_read` in `bta_table.c` against a table
(`ED_KINDS`); a new kind is a row there, a case in `cell_open` and one in
`cell_value`. `Editable: true` is `Editor: "Text"`. **A cell is still text**:
every kind reads the cell and writes text back, so `Add`, `Cell`, `Data`,
`SortBy` and the `.form` know nothing of editors. Per row, `SetEditable` and
`Data`'s `Editable: false` shut a cell before it is typed in; `CellEditor(row,
column)` is asked as an edit begins (`false` refuses, an object is this edit's
editor, `Kind` included except to or from `Check`); `CellEdit`'s string answer
is what is kept. `EditCell`/`EndEdit` are the gesture from code, and the road
`tests/widgets`' `TableEditors` takes. The names were compared against GTK3's
renderers, Qt, WinForms, WPF, Delphi, DevExpress, Lazarus, Gambas, Swing, JavaFX,
Xojo and AG Grid; `ActiveText`/`InactiveText` and not `Checked`, because every
check here says `Active`, and not `Active` alone, because that is a boolean
everywhere else. What bit, all of it measured with a real pointer on an `Xvfb`
with a window manager, since none of it reaches the suite:
- **A flat table's `SetCell` did not redraw, and nothing said so.** GTK 4.22
  keeps the widgets of an item that is the same object across `items-changed`
  and does not bind them again, so `table_row_changed`'s `items_changed(at, 1,
  1)` changed `Cell()` and left the screen as it was -- `SetCell`, `SetIcon`,
  `SetUri`, a taken edit, all of them, for as long as the suite only read
  `Cell()` back. A row emits `changed` now and every bound cell listens
  (`cell_fill`, connected in the bind, disconnected in the unbind, which every
  column has for that reason). **A tree was believed immune -- it gets fresh
  `GtkTreeListRow` wrappers -- and it was not**: the tree half of
  `table_row_changed` told the store and emitted nothing, so a tree cell
  changed from code after it was drawn stayed exactly as it was, measured by
  hand on 4.22 with a branch header that never dimmed while the same call on a
  flat row repainted it. Both shapes emit the row's `changed` now.
- **A lock dims a cell in any column, and it used not to.** The `dim-label`
  class lived in `cell_show`, which runs only for a cell that has a `BtaCell`
  -- and a column with no `Editor` builds none -- so `SetEditable`'s promise
  (*the cell reads dim and does not open*) was kept only in columns that
  declare an editor. A plain column's locked cell stayed exactly as it was, and
  the columns a header or a summary row lives in are the plain ones. `cell_fill`
  applies the class for the cells without a `BtaCell` too, so `Data`'s
  `Editable: false` says the same thing on an on-demand table. Measured by
  hand: the class is the theme's `.dim-label` (about `0.45` of the text's
  black, read off a capture), and no suite assertion can see a class -- the
  same reason the flat redraw above is on the by-hand list.
- **A class a cell wears has to come off the widget, not the row.** `SetStyle`
  puts one theme class on a cell -- `"heading"` for a row that is a group
  rather than a file -- and the cell's **widget is recycled across rows** while
  the class belongs to one row's cell, so the class applied last is kept *on
  the label* (`bta-cell-style`) and removed at the next fill, or the next row
  to use that widget wears it. `""` and a cell that never had one end in the
  same place, and the runtime's own `dim-label` (a locked cell) is a different
  class that can be worn at once. The suite can see the call's contract and not
  the class -- painter state -- so the look is measured by hand, like the dim
  above.
- **The press is heard on the column view, not on the cell.** With an edit open
  in one row, GTK's own gesture on *another* row claims that row's press in its
  capture phase, before a capture gesture on the cell under it runs: the second
  row was selected and never opened, while a cell of the same row opened fine.
  One capture `GtkGestureClick` on `w->inner` finds the cell with
  `gtk_widget_pick` -- **up and down**, because a row grown by an open field
  puts the next row's press in GTK's cell padding, which picks
  `GtkColumnViewCellWidget` and not our box.
- **The edit begins on the press, not the release.** The press moves the focus,
  the edit open elsewhere commits, and a release whose widgets moved in between
  was not delivered. The queued begin names the row and the column, not the
  box, and looks the cell up again.
- **Nothing ends an edit inside a GTK signal.** Enter, Escape, the focus leaving
  and a popover closing queue an idle (`cell_settle`) holding the box and the
  edit's `gen`; ending runs the program, which may empty the table. No queued
  job holds a `JSValue`: the table is a weak reference to `w->gtk` looked up
  through `BTA_WIDGET_QUARK`. **An unbind with an edit open is not its end** --
  a store telling a row changed unbinds and binds it again at once -- so it is
  asked a turn later, and an edit whose row scrolled away is committed, not lost.
- **`xdotool click` is not a hand, and the difference hid a whole bug.** It
  presses and releases with no time between, and a person leaves a tenth of a
  second. A press inside an open editor hands the focus to GTK's row widget at
  the press; the edit took that for leaving and committed before the release,
  taking the calendar's button away under it -- so clicking the button closed
  the edit and the calendar never showed, while every `xdotool click` probe
  opened it. `on_view_pressed` notes a press inside the editor and
  `SETTLE_BLUR` gives the field its focus back when the focus went to an
  ancestor of the editor right after one. **Probe a gesture with `mousedown`,
  a sleep and `mouseup`**; the fast form proves nothing about a hand.
- **Two walks, two directions.** F2 looks for the cell *up* from the focus
  (`cell_under`), and a press in a cell's padding looks *down* from GTK's cell
  widget it picked; one helper for both answered one of them wrong.
- **A frameless `GtkButton` still has a button's floor**: the `…` of a `Custom`
  cell made every row 51 high against 36. It is a label, `can-target` off.
- **A day is picked by a press, Enter or Space, never by an arrow key** -- and
  in GTK 4 the arrows did not move the day at all. They move a focus ring over
  the days, leave the selection where it was, and Enter does not select the
  day under the ring (only Space does, and nothing public says which day the
  ring is on): three arrows and Enter committed the day the calendar opened
  on, measured. The calendar's key handler moves the *selection* by a day or a
  week, across months, and Enter or Space commits what is selected. It also
  takes the focus when the popover maps, which otherwise lands on the month's
  back arrow. A press is marked in the capture phase so its `day-selected`
  commits and an arrow's does not.
- **A `Number` rounds as a person rounds**, and printf does not: `%.1f` of
  12.25 is `12.2` (half to even) and of 1.005 is `1.00` (1.00499... in binary).
  `number_text` takes the double's shortest text and rounds it as a decimal, a
  half away from zero -- `Decimal`'s default. **The spin rounds what it shows
  with printf too, and reads its own text back as the value**, so it is handed
  the number already rounded, or 12.25 opens as 12.2.
- **The kinds are published, not copied**: `Widget.PropertyOptions("TableView",
  "Columns.Editor")` answers them out of `ED_KINDS` (`table_options`), which is
  what the designer's column dialog (`ColumnForm`) offers after its own `None`
  and `Link`. The dialog rewrites a column's cell keys only when a cell field
  was touched, so renaming leaves an old `Editable: true` alone, and it hands
  the result to a scratch `TableView` on OK: **the runtime's refusal is the
  dialog's**, rather than a second copy of `ed_spec_read` in the IDE. An edit
  redraws the list without filling the fields back -- writing a `TextEditor`
  from inside its own `Change` is GTK's *invalidate all outstanding iterators*
  warning, and it appeared in the suite's output the first time.
- **An open editor made its row two pixels taller, and the theme did it.** An
  entry, a spin button and a menu button each carry a `min-height` (34 here) and
  padding beyond what a cell's label asks for, so opening any cell grew its row
  36 -> 38 and shifted the table (`examples/plan`: every editor but the check).
  `cell_editor_style` puts `bta-cell-editor` on the editor and one display-wide
  rule takes the floor off. **The selector needs the theme's specificity**:
  `.bta-cell-editor` alone left the spin at 38 and the date at 37, because
  Adwaita's is `spinbutton:not(.vertical)`; `spinbutton.bta-cell-editor:not(.vertical)`
  (and its `> text`, `> button`) is what wins. Measured with a probe that reads
  `RowHeight` before and after `EditCell` on each kind; no suite assertion,
  since the row height is a frame behind the open.
- **A held row's lock is asked of the row, not of the cell**: the rebind
  `SetEditable` asks for comes on GTK's next frame, so `EditCell` right after it
  read the old answer.
- **F2 found leaves, and a commit left the keyboard on nothing.** `cell_under`
  walked *down* from the focus, and a tree's chain is
  `GtkColumnViewRowWidget -> GtkColumnViewCellWidget -> GtkTreeExpander ->
  GtkBuiltinIcon` -- the arrow is the expander's first child and the box its
  child, so the walk ended on an icon; and *after* a commit the focus is GTK's
  wrapper for the row, which telling the store the row changed *rebuilt*, so
  the keys went to the toplevel and no control heard them. Now the cell is the
  box the focus is **inside** (walk up), F2 off a cell is the **selected row's
  first field**, and `cell_finish` puts the focus back **after** the report.
  Keys and a pointer, so on the by-hand list.
- **A flat row the program removed under an open edit was raised as
  `CellEdit(-1, ...)`.** The commit is queued, and a flat table's address for a
  row is its *position* -- which is gone with it. A tree keeps its key and an
  on-demand row is the program's to store, so only the held flat shape is
  reported now: it is not raised at all.
- **`CellEdit` says what ended the edit, last: `how`.** `"enter"`, `"tab"` and
  `"shift-tab"` are the grid's move-on keys -- the keys are consumed, and an
  edit that ends with one is reported even when nothing changed, because the
  program reads the reason and moves; `"pick"` is a day, an item or a tick
  chosen; `"focus"` is the keyboard leaving; `"code"` is `EndEdit`; `"left"` is
  the row unbound, scrolled away. Tab was let go before, so it walked the focus
  out of the grid and the edit ended as a blur that said nothing about where the
  reader meant to go.
- **The current cell is the table's** (`CurrentCell`, `CellChange`): the press,
  F2, `EditCell` and an assignment move it, and a class on the cell's box draws
  it (`.bta-cell-current`, an `outline` so marking a cell does not shift its
  text by a pixel -- a border would). The class is applied at every bind
  (`cell_fill`), so a row scrolled back into view is drawn current with no
  bookkeeping, and moving it finds the drawn cell with the walk `F2` already
  takes: once per move, never per frame. Assigning `CurrentCell` selects the row
  as a press would; the row is held, and every verb that empties a table --
  `Clear`, `RemoveRow`, `RemoveNode`, `Count` -- drops it.
- **Enter is offered to the program before the view activates the row.** GTK's
  column view claims Return for `Activate` (the double click's other half)
  *before* the bubble phase, where a control's `KeyPress` is heard -- measured
  on 4.22: a grid whose Enter moves the cell never heard it, and the row's
  dialog opened instead. So `on_table_key` raises `KeyPress` for the
  Return family itself, and **a handler that returns true consumes it**; one
  that does not gets the same activation as ever. With an edit open it is the
  editor's Enter, not the view's -- checked there, because the capture on the
  column view runs before the editor's own.
- **A `Check` column works on a tree, and the row there is its key.** A tick
  turned on a node raises `CellEdit(key, column, "true"|"false", "pick")` --
  the same contract as the flat table with the address changed -- and a cell
  shut with `SetEditable(key, column, false)` draws its tick and reports
  nothing when it is pressed. That pair is what a check *list* of files is
  built on, and it is asserted in `tests/widgets`' `TableEditors`; the IDE's
  Changes page is the application that asked. A tree can be `MultiSelect`
  too now (see *Several rows of a tree*); the ticks are for a list whose
  choice outlives the selection, and the selection for rows acted on at once.

## Several rows of a tree

`MultiSelect` was refused on a tree -- `Selection` answers positions of the
visible list, and a set of them names other nodes after a fold -- until a plan
whose rows are indented together asked for it. The answer to the positions is
**`SelectedKeys`**: the selected nodes' keys in the order shown, and assigning
selects exactly those (revealing each, refusing an unknown key before anything
changes, raising no `Select`). `Key` with several selected is the row the reader
is on: the `CurrentCell` row when it is selected, otherwise the first selected
shown (`table_reader_position`, which F2 off a cell uses too). `Selection`,
`Select`, `Deselect` and `SelectAll` work on a multiple tree, by visible
position. What bit, measured on 4.22 with `TableMultiKeys` driving a child
through `xdotool`:
- **Every helper read a `GtkSingleSelection` and answered nothing otherwise**
  (`table_tree_model`, `table_selected_node`, `cell_of_selection`), so a
  multiple tree was "not a tree" to `Key`, the fold verbs and F2.
  `table_sel_list` answers the list under either kind. And `MultiSelect`
  handed `table_use_model` the **store of roots**, which on a tree would have
  made it a flat list of its roots: the swap carries the list the old selection
  was over, and the selection with it (positions mean the same rows in the
  same list), quietly.
- **A change to one node costs the selection of every row its store
  rebuilds**: the tree model answers `items-changed` with fresh
  `GtkTreeListRow`s, and `GtkMultiSelection`'s by-identity memory of removed
  items does not match a new wrapper. `SetCell` on a multiple tree kept one of
  two selected rows; `table_keep_selection` puts the set back (one
  `set_selection`, one `Select`), and `SortBy` does the same. **A fold drops
  the rows it hides from the selection** -- GTK's answer, and documented
  rather than undone.
- **GTK extends a Shift+click from *its* anchor, which only *its* selections
  move.** A press on an editable cell is claimed (see *A table cell's
  editors*) and selected through the model, so GTK's anchor stayed on the row
  clicked before: a plain click on row 4 and a Shift+click on row 2 selected
  2..3, not 2..4. `table_select_at` selects through the list's own
  `list.select-item` action, which is how GTK's click does it and moves the
  anchor too. The action lives on `GtkListBase`, so it is activated on the
  column view's internal `GtkListView` child (found by type):
  `gtk_widget_activate_action` looks *up* from the widget it is given.
- **And Ctrl/Shift presses are GTK's**: on a `MultiSelect` table the capture
  gesture does not claim them, opens nothing and leaves the current cell where
  it was -- the anchor's end of the range.
- **Shift+Up/Down is the table's, not GTK's.** GTK's binding extends from its
  keyboard focus to its anchor, and neither follows a selection made from
  code -- a sheet's Enter moving `CurrentCell` down left Shift+Down selecting
  from the row the reader had left (the whole tree, measured, against the two
  rows meant). `table_extend` keeps no state: the anchor is the reader's row,
  the moving end is the far end of the selection when it is one run from the
  anchor, and the anchor otherwise. Plain arrows are still GTK's and go back to
  one row; so does a plain click.

## A table beside another view: the geometry it can say

A scheduler, a diff, anything that puts a list next to a drawing needs three
numbers from the list — where its rows are scrolled to, how tall one row is and
how tall the heading row is — and **`GtkColumnView` has none of the three.**
There is no row-height getter (GTK measures rows through the cell factories and
keeps the number to itself), no scroll accessor (the `GtkColumnView` is the
scrollable child of a `GtkScrolledWindow` this control creates, and the
adjustment was never exposed), and no header getter (the heading is a child of
the column view and nothing says which one). So `RowHeight`, `HeaderHeight`,
`ScrollY` and `ScrollMaxY` are all read out of what GTK *does* publish: the
adjustment's `upper` and `page_size`, and the column view's own allocation. Do
not go looking for `gtk_widget_get_first_child` to find the header — that is
reading a child list that is an implementation detail, and `page_size` says the
same number without naming what sits above it.
- **A row's height is the rows' *natural* height over the rows that are
  *drawn*.** Two things had to be got right here, and each one was got wrong
  first by an application that measured it:
  - **The count is the drawn one.** In a tree, `Count` is every node at every
    level and a folded branch is in neither `Count` nor the height, so dividing
    by `Count` answers a row that gets shorter every time something is folded.
    Measured on a tree of fifteen nodes: the wrong answer was a third short with
    one branch folded, and it would have been *worse* the more the user closed.
    The column view's own model is the flattened list in tree mode, which is the
    count to divide by.
  - **The height is `gtk_widget_measure`'s, not the adjustment's `upper`.**
    `upper` is `max(content, page_size)`, so a plan of three tasks in a tall
    window -- the plan that always fits -- divides the whole viewport and
    answers 102 for a row that is 36. `bintana-project`'s view check caught it
    on the fixture with three tasks. Measured on that case: `nat` is 133, the
    heading is 25, the three rows are 36 each and `upper` is the 575 the
    viewport is.
- **`HeaderMinHeight` exists because the heading does not follow the font.** A
  table at 10, 11, 12 and 13 points has rows of 36, 37, 39 and 41 pixels and a
  heading of **25 in every one**: the theme sizes the `header` node and not the
  control, so "make the heading taller" has no answer in the font. The floor is
  set on the heading widget -- the same `gtk_widget_get_first_child` walk
  `table_heading_at` already does over GTK's own structure, checked in 4.10 and
  4.22 -- and it moves the heading and nothing else: the rows and the rows' extent
  are the theme's still. What it bought was a chart beside a list putting two
  rows of axis type in the same band without the type having to be 7 points.
- **There is no way to read a widget's ground, and there never will be one in
  GTK4.** Measured on 4.22: `gtk_style_context_get_property` is gone (not
  deprecated, gone) and `gtk_style_context_lookup_color` answers `false` for
  every name tried — `background-color`, `view_bg_color`, `white`, all of them.
  The painter's note in `bta_paint.c` says this and is right about a control
  painting *itself*; it does not reach **two controls side by side**, which is
  what an application asks when a chart has to sit on a list's surface. A
  transparent background is not the answer either: it leaves the scroll view's
  own ground showing, and on a theme that does not paint a viewport and a list
  alike the seam is still there — which is what `bintana-project` measured on a
  real desktop.
  **The road out of that is the class, not the value.** A theme paints a surface
  with `.view` -- Greybird's own rule is `.view, iconview, .view text, ... {
  color: #212121; background-color: #fcfcfc; }` -- and a `GtkColumnView` wears
  that class *itself*, which is how the theme writes it (`columnview.view`). So
  the answer for "the same ground as the list" is `Style = "view"` on the other
  control, and it was found that way, on a real screen, after two values that
  changed nothing. Worth knowing beside the measurement above: **a control
  paints no background of its own**, so a `Background` set on a `DrawingArea` is
  a no-op, and a value written on top of the class that works is worse than
  nothing -- the runtime writes it at `PRIORITY_APPLICATION + 1`, above the
  theme's, and the two fight.
  **Nothing in `Background` was widened for it, and that is the point.** It takes
  a value; a theme's own name is not one and is refused, and so is the keyword
  `transparent` (the parser is `gdk_rgba_parse`, which knows the spellings that
  carry a value). Both were tried by an application that got nothing twice, and
  both are held as refusals so the next one does not spend the afternoon: the
  road is `Style`.
- **Both numbers are `0` until the scrolled window has a viewport**, and a
  control in a `Fixed` never gives it one: it is handed a rectangle and the
  window inside it keeps a zero-sized viewport. So `page_size` is `0`, the
  heading measures as the whole control, and `nat - heading` divides the
  heading into every row. `TableGeometry` puts its tables in a `Scroller` of
  their own because of this, and a test that measured in a `Fixed` saw 24 rows
  of 37.
- **A table with no columns has no heading row at all**, so `HeaderHeight` is
  `0` — and `0` also means "not laid out yet", which is what the documentation
  says. The distinction is the test's: `TableGeometry` waits for a number to
  come and a table built without `Columns` never gives one, which is how the
  empty-table assertion had to be given a column to be true at all.
- **The numbers are a frame behind the rows.** A row added in this turn has no
  allocation yet, so `RowHeight` is the one before it and `ScrollMaxY` the one
  before that — the same rule `bta_scroll_set` is written around, and the reason
  `TableGeometry` waits with `until` instead of asserting as it goes.
- **Connect the adjustments with `bta_scroll_watch`**, which is also what keeps
  the finaliser's sweep from leaving two handlers pointing at a freed
  `BtaWidget`. They are not the widget, so a hand-rolled `g_signal_connect` on
  the table's own adjustments would fire into freed memory at teardown — the
  failure `tests/asan.sh` is the one that reports.

## A column dragged to another place

- **GTK's own reorder does nothing here.** `gtk_column_view_set_reorderable`
  is a `GtkGestureDrag` on the header row, and the title's click gesture
  (`click_pressed_cb` in `gtkcolumnviewtitle.c`) claims the press and cancels
  it -- measured on 4.22.5 when the issue was written, in a bare
  `GtkColumnView` too. `Reorderable` is a drag of this runtime's own: the
  heading press (capture, unclaimed) arms it, a capture-phase
  `EventControllerMotion` follows the pointer, a capture-phase
  `EventControllerLegacy` sees the release, and `gtk_column_view_insert_column`
  moves the column -- cells and factories with it, nothing rebuilt.
- **Consuming that release breaks the next click.** The first version returned
  `TRUE` so the title would not sort a heading that was only being moved; the
  title's gesture and the table's own heading press then never had their
  release, and the next click on a heading raised `Sort` but no
  `HeaderClick`, and the drag after it sorted instead of moving. The title's
  `GtkGestureClick` is reset once the pointer passes the drag threshold
  (`title_cancel_click`, found through `gtk_widget_observe_controllers`), and
  the release goes on. `TableReorderDrag` goes red either way.
- **A moved column's title stays where it was among the header's children.**
  `insert_column` allocates it at its new x; the child order is the order the
  columns were made. `table_heading_at` counted children, so after a drag a
  press on a heading answered for the column that used to be drawn there
  (`HeaderClick 3` for column 1). Every walk of the titles sorts them by x
  (`table_titles_shown`) and **pairs each title with the declared column by the
  words it draws** -- the one thing a move leaves with it, since GTK has no
  public accessor for a column's header. So the answer is also right in RTL,
  where x order is the reverse of the declaration, and so is the drop target.
- **A column's index and its place are two numbers.** Each
  `GtkColumnViewColumn` carries the index it was declared at (`DECLARED_KEY`);
  `Sort`, `SortColumn`, `HeaderClick` and the heading's menu go through
  `column_declared`/`table_column`, never the position in
  `gtk_column_view_get_columns`. `ColumnOrder` is read-only on purpose: with a
  setter the serialiser would write `[0, 1, 2]` into every `.form` with a
  table, and the order is the person's, not the design's.

## A table beside a table: widths, the horizontal position, no headings

What a frozen half or a row of totals needs from the table it stands beside,
added 2026-11-06 and measured first with two real tables on `Xvfb`:

- **Two tables scrolled together stay in line to the last row.** `ScrollY`
  assigned from the other's `Scroll`, with one of them wider than its view and
  so carrying a horizontal bar: both answered the same `ScrollMaxY` (6825 over
  200 rows), because GTK 4's scrollbars overlay the content and take no room.
  A theme with non-overlay scrollbars would change that, and has not been
  measured.
- **`Columns` answers what was declared, on purpose** (a `.form` must not
  save a measurement), so `ColumnWidths` is the drawn one: measured on the
  headings with `table_titles_shown`, the walk `HeaderClick` makes, which is
  the only place a self-sized column's real width exists. With `Headers` off
  there is nothing to measure, and a column answers its fixed width.
- **`ColumnResize` is `notify::fixed-width` on each column**, which GTK sets
  when a heading's edge is dragged; connected after the declared width is set,
  so building columns raises nothing, and watched (`bta_widget_watch`) and
  forgotten when columns are rebuilt, since the column is not the widget.
  `testTableColumnResize` drags an edge with `xdotool`.
- **`Headers = false` hides the header row widget** -- the first child of the
  column view, the same node `HeaderMinHeight` sizes -- and `HeaderHeight`
  answers `0`.
- `ScrollX`/`ScrollMaxX` are the shared `bta_scroll_get`/`set` the `Scroller`
  and the editors use; the table's scrolled window already had both axes.

**`lib/datagrid` is the first user of all of this**: frozen columns, totals and
one sort out of four tables. Two things it found: a component added from code
raises its events on itself (`On`), not on the form -- only the `.form` loader
binds it -- so a test listens with `On`; and a script library's helpers are
globals in every project that `uses` it (`api.sh`'s count of top-level names
in `lib/` went from 38 to 43), so it is a module and exports `DataGrid` alone.


**Two tables that are one grid draw two selections unless told otherwise.**
The theme greys a selected row whose list does not hold the focus
(`listview:not(:focus-within) > row:selected`), so `lib/datagrid` showed the
same rows blue in the half clicked and grey in the other. The answer is a rule
in `runtime/css/base.css`, not a property: a container wearing
`shared-selection` draws the unfocused tables' selection with the theme's
`@theme_selected_bg_color`/`fg_color` while any table inside has the focus.
There is no widget snapshot to assert it with from a test; it was measured on
an `Xvfb` with `xfwm4` and `tests/probe.sh pixel` -- the frozen half
`srgb(197,197,197)` without the class, `srgb(53,132,228)` with it, and both
grey once the focus moved to a button.

**And the hover is one too.** `:hover` belongs to the table the pointer is in,
so the row beside it stayed plain. A table now says which row is under the
pointer (`Hover(row)`, a motion controller on the column view: the picked
widget up to the internal list's child, then down its first cell to the
widget carrying its `GtkListItem` -- GTK keeps no position on a row widget)
and draws a row a program names as hovered (`HoverRow`, class `bta-row-hover`
on the row widget, put again at every bind since a scroll moves a widget to
another position). The colours in `base.css` are the theme's weights in its
named colours: `alpha(@theme_fg_color, 0.05)` is Adwaita's `rgba(46,52,54,0.05)`
and `mix(@theme_selected_bg_color, @theme_fg_color, 0.1)` its `#347cd3`.
Measured: both halves `srgb(244,245,245)` on a plain row, `srgb(52,124,211)` on
the selected one, the row of totals the same. After a wheel scroll GTK's own
hover is gone until the pointer moves, and so is the mirrored one.
The theme hovers a *grey* selection blue as well (`row.activatable:selected:hover`
outweighs `listview:not(:focus-within) > row:selected`), so the mirrored rule
does too: limited to a focused table, a row chosen above and then the totals
chosen below left the row above blue in the half under the pointer and grey in
the other -- `srgb(52,124,211)` against `srgb(197,197,197)`, now both the first.

## A rectangle of cells

**`SetRange(fromRow, fromColumn, toRow, toColumn)`** marks a rectangle with the
class `bta-cell-range`; `ClearRange` takes it off. The endpoints are **visible
positions and columns**, inclusive and in either order, not row pointers: a
range may open on a row that is not drawn, and `cell_fill` already receives the
position the model bound. A **tree refuses it**, because a node is addressed by
key and its position moves when a parent folds.

- **The class is applied at the bind, like the current cell's**, and the rows
  on screen are told their cells changed -- `table_range_paint` walks the row
  widgets, gets the row object and emits `changed`, so `cell_fill` runs again.
  Only the drawn rows are touched; the model paints the rest when they come
  back.
- **An on-demand row has no `changed` of its own.** The bind used to connect
  the signal only when `row->cells` existed; `SetRange`'s walk emits `changed`
  on a virtual row too now, so the class reaches it. The row is held by the list
  item (`FILL_ROW_KEY`) exactly as a held one is.
- **The mark is a class and not a frame.** `runtime/css/base.css` paints it with
  the selection colour at a fifth, **on the cell widget and not its content
  box**: a background on the box stopped at the text and left the cell's
  padding as a pale strip. The box's parent is the cell (the expander in a
  tree's first column), which is what `cell_fill` marks; `bta-cell-current`
  makes the same bargain, and an application's `app.css` can paint either its
  own way.
- **A tree's positions are its rows as shown**, so `SetRange` takes a tree too:
  a fold moves every position under it, and the rectangle is a picture of where
  the rows were. `lib/datagrid`'s `drawnRows` is the same list with a `null` for
  each group heading, which is what keeps a heading from being a cell.
- **`lib/datagrid` gets the gesture from the table's own events.** `MouseDown`,
  `MouseMove` and `MouseUp` already arrive in JavaScript with local coordinates
  -- measured with a real pointer -- and `DataGrid` maps them with
  `HeaderHeight`, `RowHeight`, `ScrollY`, `ScrollX` and `ColumnWidths`. A press
  marks one cell, Shift extends from the anchor, a drag follows the pointer, and
  `Copy` answers the rectangle instead of the rows. **Ctrl+click is still
  the table's row selection**, and lets the rectangle go, so whole rows remain
  reachable. In a grouped grid the positions include the group headings: a
  rectangle speaks of data rows, a heading is not a cell, and the fold moves
  every position under it -- `drawnRows` puts a `null` where a heading is.
- **The arrows are the cell's before they are the row's.** GTK's list view
  takes Left/Right/Up/Down for its row selection in the bubble phase, so
  `on_table_key` -- the table's own capture-phase controller -- raises
  `KeyPress` for them first. A handler that answers true consumes the key and
  the row does not move; one that answers false falls through to GTK as before.
  **An open editor keeps its arrows**: the capture controller checks
  `table_find_cell(..., -1, -1)` and skips them while one exists, because the
  field is focused and its caret is what the key is for. `DataGrid` gives the
  key to the current cell: a plain arrow moves the anchor and collapses the
  rectangle, Shift extends it, and the key is consumed even at the first or
  last row or column -- an arrow with nowhere to go must not fall through and
  select a row.

## Tab, and where the focus comes back to

**GTK's default walked every row with Tab and, coming in backwards, chose the
last row.** Read in GTK 4.22.5's `gtklistbase.c`: under `GTK_LIST_TAB_ALL`
(the default) a list entered with Shift+Tab focuses item `n_items - 1`
whenever its focus position is valid -- and it is, as soon as the list was
filled in one `items-changed` (the item manager moves an invalid tracker to 0).
If that item has no widget (scrolled away, which is every long table), the
fallback is `gtk_list_base_grab_focus_on_item(..., select = TRUE)`: **it is
selected**. In `lib/datagrid` that was one Shift+Tab from the scrolling half to
the frozen one choosing row 399 of 400 -- and with 20 rows, nothing, since the
last item had a widget. Measured with two plain tables too: no grid needed.

- `gtk_column_view_set_tab_behavior(GTK_LIST_TAB_ITEM)` (4.12): Tab leaves the
  table, and coming in goes back to the focus position.
- The focus position follows a row chosen from code: `table_select_at` and
  `CurrentCell` call `gtk_column_view_scroll_to(..., GTK_LIST_SCROLL_FOCUS)`,
  which moves the position and grabs the focus **only if it is already within
  the list** (`GTK_STATE_FLAG_FOCUS_WITHIN`), and brings the row into view.
- A row the person scrolled away from and then Tabs back to is still grabbed
  through the fallback, which selects that same row: harmless for one row, and
  on a `MultiSelect` table it narrows the selection to it -- not fixed.
- **A press on a cell with no editor makes it current** (`table_press_plain`):
  only editing columns carry a `BtaCell`, so before this a grid with one
  editable column did not know which other cell was clicked. The address is
  read off `ITEM_KEY`/`COLUMN_OF_KEY` on the cell's top widget, and the press is
  not claimed.
- `CurrentCell` on a row already selected leaves the selection alone, so Tab
  along a row of a `MultiSelect` grid keeps the rows chosen.

## A fold the person made, a tree's batch, and a tree with no outline

**`NodeToggle(key, open)`.** GTK has no fold signal on the view; each
`GtkTreeListRow` says `notify::expanded`. The row bound to the expander
column is watched while bound (`FOLD_*` keys on the list item, connected in the
bind, taken off in the unbind). Two things measured:

- **Closing a parent says `expanded` on its children too**, as GTK drops their
  rows: closing `a` reported `a1` and `a2`. So the report waits for an idle --
  no JavaScript inside GTK's change to the flattened list either -- and then
  goes out only for a node that still has a row and is still as reported.
- **GTK's keyboard does not fold a table's node**: `+`, `-` and Shift+Left on
  a focused row did nothing on 4.22, since `GtkTreeExpander`'s bindings want
  the focus on the expander. So `table_fold_key` does it, in the table's
  capture-phase key handler: Right opens or goes to the first child, Left
  closes or goes to the parent, `+` `-` `*` -- and reports each fold through
  the same idle, with `folding` up so the bound row's notify is not a second
  report. A key with nothing to do (Right on a leaf) is left to GTK.
- **A claimed press takes the focus to the table** (`on_view_pressed`): a press
  on an editing cell is claimed so the editor can open, and GTK's row never
  grabbed the focus; when `CellEditor` refused, the focus stayed elsewhere --
  `lib/datagrid`'s group row clicked in Price, and `-` went into the filter.
- Verbs (`ExpandNode` …) and `AutoExpand` bump `folding`, and raise nothing:
  a handler mirroring one table into another must not hear its own doing.

**`AddRows(rows, nodes)`** -- the tree's batch. A node added with `Add` is one
`items-changed` through the tree model and GTK's list item manager walks the
list each time: `lib/datagrid` grouping by node took 0.8 s for 2000 rows,
7 s for 10 000 and 23 s for 20 000 (RelWithDebInfo). In one batch -- children
of a parent new in the batch appended before it is shown, the rest one
`splice` per parent already shown and one for the roots -- 20 000 is 0.23 s.
**`Style` with the node** for the same reason: 640 `SetStyle` calls on group
rows were 390 of the 480 ms grouping 2000 rows.

**`Tree: false` on every column** draws no outline at all (`carrier = -1`):
the rows nest and fold, with no arrow and no indent. The grid's scrolling half
uses it: with the outline, its first column's dates were indented and cut, and
an arrow sat there that folded nothing the frozen half's did not already.

## What a row's change costs (2026-12-23)

- **GTK answers any `items-changed` by walking every row it has**, one row or
  all of them, so whatever tells a store once per row is quadratic. Measured,
  before and after:

  | what | before | after |
  |---|---|---|
  | `SetCell` over 20 000 rows | 2836 ms | 11 ms |
  | `SetCell` x100, tree of 8000, all selected | 23 879 ms | under 1 ms |
  | `Selection` with a filter hiding half of 20 000 | 1333 ms | 2 ms |
  | `DataGrid`, 10 000 rows, `SetCell` x100 | 590 ms | under 1 ms |
  | `DataGrid`, 10 000 rows, `RemoveRow` x100 | 1184 ms | 56 ms |

- **A cell written does not tell the store** (`table_row_changed`): the row's own
  `changed` signal is what repaints, in both shapes, and always was. Telling a
  tree's store also made its rows afresh, which opened a node the reader had
  closed and cost the selection, put back at a quarter of a second a cell.
- **`Filter` is asked again about the row that changed and no other.** The store
  is told only when the answer moved, and `st->answered` keeps `on_rows_changed`
  from asking everybody. A row removed takes its own answer with it first, so no
  pointer that is gone is left in `hidden`; that was the reason for asking again.
- **Crossing one position back is a search** (`table_view_to_row`), so a loop of
  them is quadratic: `Selection` walks the rows held once and counts the shown.
