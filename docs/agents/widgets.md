# Widgets and GTK

The traps and decisions of this area, each with what it cost and the rule it left. [`AGENTS.md`](../../AGENTS.md) states the rules that apply to every change; this file is the evidence behind them and the detail that only matters here.

## Containers, lists and pages

- **GtkStack picks nobody when its visible child leaves**, where GtkNotebook goes to a neighbour: a
  `Switcher` was left blank, `Current` at `-1` and no `Switch`, with the other pages on the strip.
  `bta_switcher_heir` chooses before the removal, in `bta_container_detach`, so `RemovePage`, `Delete`
  and moving the page elsewhere share it; `Clear` takes the showing page out last, or it would say
  `Switch` for each page on its way out.
- **A `GtkStack` cannot be reordered and its pages are addressed by name.** GTK
  offers nothing for either, so a `Switcher` counts pages by walking the stack's
  children and `Reorder` takes every page out and puts it back -- referencing
  each one first, since removing it drops the last reference GTK holds, and
  blocking the `Switch` handler for the duration, or a rebuild that ends where it
  started reports a fistful of switches nobody made. A page's title lives on the
  `GtkStackPage`, which goes away with the page, so it is carried across by hand.
- **A page that is not on screen still reports `Visible: true`, and keeps the
  last rectangle it was given.** A `GtkStack` does not hide its pages — it
  allocates only the visible one — so `Bounds()` on the page behind answers
  yesterday's number and `Visible` answers true either way. Measured on a
  `Switcher` whose pages were a 240-wide panel and a button: after the swap the
  panel still read `w=240`, and the button read `w=0` until its page was first
  shown. *Which page* is `Current`, and that is what a test asks. **And the stack
  measures every page, visible or not** — which is what makes it right for a view
  that swaps (the column keeps its floor) and wrong for a panel that folds (the
  half could not go under the far page's minimum; `docs/agents/layout.md`). The
  GTK switch for the second, `hhomogeneous: false`, is not exposed yet, and the
  `Homogeneous` a `Switcher` already answers is the inherited no-op
  `docs/agents/runtime.md` describes.
- **An order lives in one function, `bta_container_reorder`, and three callers
  ask it**: `Reorder(child, index)`, `Raise`/`Lower`, and the designer's drag.
  It sits beside `bta_container_attach`/`detach` because it is the same
  knowledge — what a slot does with a child — and because an index has to mean
  the same thing to all three. It did not: `Raise()` on an overlay's base moved
  it to last sibling while `overlay->child` still pointed at it, so the base went
  on filling and painted *over* its own floaters. `Container.Placement` is the
  same knowledge published (`Coordinates` `Order` `Layers` `Pages` `Halves`),
  because the IDE was keeping a table of class names instead and it drifted:
  `Overlay`, `Flow` and `RowList` reached the palette classified as boxes.
- **A `GtkListBox` and a `GtkFlowBox` keep their children in a `GSequence` of
  their own, so a sibling move is not a reorder.** Indices, the keyboard walk,
  headers and the filter all read that sequence, and `gtk_widget_insert_after`
  does not touch it — so a reorder goes out through `remove` and back in through
  `insert`, at which point three things bite. The wrapper must be referenced
  across the two calls: the box holds the only reference and `remove` ends in
  `gtk_widget_unparent`, so a row finalised between them takes the control's
  parent with it and leaves a control that exists, answers, and is in no list.
  The handlers must be blocked, or a move that ends where it began reports a
  `Select` nobody made. And **the row must be unselected before the remove**:
  `gtk_list_box_remove` clears the box's own pointer but leaves
  `ROW_PRIV(row)->selected` set, and `gtk_list_box_select_row` returns early on a
  row that already claims to be selected — so the row comes back *drawing*
  selected while `Index` answers `-1`, and nothing but a click gets out of it.
  One more, for the future: `insert` ignores its position when a sort function is
  set, so a `Sorted` property on either would make `Reorder` a silent no-op.
- **A `GtkAspectFrame` is not a `GtkFrame`**, and that one fact is most of what
  `AspectFrame` cost. It descends straight from `GtkWidget`, has no caption, and
  its CSS node is `aspectframe` -- so `GTK_IS_FRAME` does not catch it, both
  `bta_container_attach` and `bta_container_detach` need a branch of their own,
  and the detach goes through `gtk_aspect_frame_set_child(af, NULL)` rather than
  an unparent, or GTK keeps its pointer and the container goes on believing it is
  full. Its `Placement` is `Single`, the sixth word: one child and one place, so
  a gesture there is *land* -- told `Coordinates` an editor offers X/Y that do
  nothing, told `Order` it asks for an order the container has not got.
- **In an `Overlay` the bottom of the stack is the layer that fills.** The base
  is a GTK *property* (`gtk_overlay_set_child`) and the floaters are a list, so
  `Reorder(child, 0)` swaps the property rather than moving a sibling — both
  widgets referenced across it, since `set_child` refuses a widget that still has
  a parent and unparents whoever was base. That makes `Lower()` on a floater mean
  *become the base*, which is a change in what that verb does in one container
  and is written down in `llm/controls.md` and `widgets.md` for that reason. A
  base swap reparents two widgets (unrealize/realize); a move among floaters is
  one `insert_after` and reparents nothing.
- **An argument taken only `if (JS_IsString(...))` is dropped in silence when it is a number.**
  `TreeView.Add` converted its key and not its parent, so `Add(2, "x", 1)` hung the node from the root,
  and a parent that is not there was an error as `"99"` and not as `99`. `undefined` and `null` are the
  only values that mean *none*; everything else is converted, before the control is looked at, since a
  `toString` runs the program (`tree_text`, `TreeKeys`).
- `GtkTreeListModel`'s child-model callback must never return `NULL`. Returning
  it for a childless node marks that node a leaf permanently, and children
  added later never appear. `bta_tree.c` returns the empty store instead and
  hides the expander reactively.
- A `RowList` puts every child in a `GtkListBoxRow` of its own, so a child's
  GTK parent is that row and not the slot. `bta_slot_child` looks through it;
  code that walks a slot's children by hand will not.
- **Telling a store an item changed costs a tree its selection, and a flat list
  keeps it.** GTK's selection model follows the *item* across an
  `items-changed`, so `SetCell` on a flat `TableView` leaves the highlight where
  it was. Under a `GtkTreeListModel` it cannot: the model answers with fresh
  `GtkTreeListRow` wrappers and the selection was on one of those. So renaming a
  node moved the selection to nowhere -- in `TreeView`'s new `SetText`, in
  `TableView`'s tree mode, and in `SortBy` before them. Every one of those
  remembers the node and puts it back; a caller that changed a cell did not ask
  to move anything. **The general shape: anything that goes through
  `items_changed` on a tree has to restore the selection**, and the reason a flat
  list does not is worth knowing before assuming the two behave alike.
- **Four controls answering the same question four ways is a bug with no failing
  test.** `ListBox`, `RowList`, `TreeView` and `TableView` are all lists, and
  they had drifted: `RowList` published three members and no way to select
  anything from code, `TableView` had `MultiSelect` and `Selection` without the
  four verbs that move a selection, `TreeView` could be emptied but never have
  one node removed, and `RowList` took GTK's `activate-on-single-click` default
  where `ListBox` deliberately sets the other one. None of that fails anything --
  it is only visible when a program moves a list from one control to the next and
  finds half its vocabulary missing. **The check is to read the four surfaces
  side by side**, which is now a table at the top of the list section in
  `controls.md`; the rule that came out of it is that what a row *is* differs
  between them and nothing else may.
- **What a `bind` connects, an `unbind` has to disconnect -- and the bug that
  proves it looks like nothing at all.** Whether a node draws a disclosure arrow
  is decided when its row is bound; a parent is routinely added *before* its
  children (`Add` takes a parent by key), so the row was bound when the answer
  was still "no children" and nothing rebinds it when they arrive. The arrow
  never appears and the folder cannot be opened -- no error, no warning, just a
  tree that does not work. The bound row has to watch its own children store
  (`items-changed`) and let go of it in `unbind`, or the next node recycled into
  that row keeps the previous one's watch. `TreeView` had already learned this;
  `TableView`'s tree mode had to learn it again.
  **And the first probe hid it**: it called `SetIcon` on the parent *after*
  adding the children, which rebinds the row and recomputes the arrow. A check
  written one call later than the bug would not have found it. When a rendered
  thing looks right, ask what else in the probe could have made it right.

## Popover, menus and accelerators

- **An ellipsized label left at `Start` is drawn as its ellipsis** (2026-11-25).
  `Ellipsize` makes the label's least width the `…`, and a control at `Start`
  is allocated its natural width -- so in a row that is itself at `Start`, or
  with the label at `Start` inside an expanding slot, the debugger's values
  panel drew every value as `…` while the protocol had carried `"\"Ana\""`.
  `HExpand` gives the slot the room; `HAlign: "Fill"` is what puts the label in
  it. The `debug` phase measures a value's `Bounds()` now.
- **A text field that applies on Enter alone throws away what was typed when
  the focus goes elsewhere.** The property grid and the menu editor did, and
  VB's property window never has: *Saludar ya* typed into `Text` and a click on
  the canvas left *Saludar*. Both apply on `LostFocus` as well. **The focus
  leaves on the press of whatever was clicked**, before that click is read --
  the canvas's glass takes it first, a tree row first -- so the edit lands on
  what it was typed for; and the menu editor relabels its row with
  `TreeView.SetText` rather than rebuilding the tree, which would have taken
  the clicked row from under the pointer.

- **`GtkAlertDialog` is not a dialog to show anybody** (2026-11-25). It has
  no title and no icon to set, and under xfwm4 `Message.Info("Listo, Ana")`
  was a 131x97 window with its text against the button; its heading was the
  literal `"Warning"`/`"Error"`, English in every language. `Message` builds
  its own window in `bta_runtime.c` now -- title `Application.Name`, the
  `dialog-*-symbolic` icon of its kind, a selectable label at 30 to 60
  characters, GTK's own `_Close` from the `gtk40` domain, Escape through a
  `GtkShortcutController` on `window.close`. **The focus goes on the button
  and not the label**: a selectable label that takes the focus selects all of
  itself. `done` runs from an idle queued in `destroy` (which also comes when
  the parent closes, where `close-request` does not), and `message_cleanup`
  destroys what is open at teardown with its `done` uncalled. With no window
  manager, `testMessageWindow` reaches it by moving the pointer over it --
  the focus follows the pointer -- and `xdotool search --name` on the
  application's name.

- **`MenuItem.Visible` is the action leaving its group** (2026-11-17). GMenu has
  no visibility; GTK's `hidden-when: action-missing` attribute, set on every
  plain and check item, drops the row while the action is not in the group,
  and an accelerator names the action, so the shortcut goes too -- one
  mechanism, no second state to keep in step. `Enabled` is the action's own
  flag and survives the trip. Two guards: only the action *this* wrapper added
  is removed, and it is put back only into an empty name, because a menu
  rebuilt under the same names fills the same group and an old wrapper still
  alive must not take the new item away. A `dynamic` item is a submenu with no
  action for GTK to look for, so it refuses. Measured: on Xvfb the opened menu
  loses the row, and `tests/widgets` `MenuVisible` presses the shortcut through
  xdotool (red when the remove is skipped: the hidden item heard Ctrl+1).
- **`Popover` is a verb, and the control that used to carry the name is gone --
  every trap this list had about it came from living in the form's tree.**
  `Popover.Show(content, anchor, [{ Rect, Position, Arrow, Autohide, Closed }])`,
  `Close(content)` and `IsOpen(content)` (`bta_popover.c`); the content is any
  control, usually a component with a `.form` of its own, drawn in its own tab.
  The control was a container with one child, it took no room, and so the
  designer could not draw, pick or drop into it (`ISSUE-popover-designer`,
  deleted as answered), it could live only in a container that allocates through
  a layout manager, `Visible` had to be read-only, and the runtime kept a
  `GtkPopoverContent` workaround in every walk over a slot. The same decision as
  `MenuButton`: it is something the runtime does, and a widget of its own bought
  a place for those problems to live. What was measured on the way, so it is not
  measured twice:
  - **Where the `GtkPopover` is parented is the whole of the design, and it is
    not the anchor.** A probe under AddressSanitizer, one anchor at a time:
    parented to a `Button`, `Entry`, `Scroller`, `SpinButton` or `DropDown` it
    works and says *Finalizing ..., but it still has children left* unless
    something unparents on `destroy`; parented to a **`ListBox` or a
    `TextView` it hangs the process at full CPU** (they manage their children
    themselves and take the popover for a row or an embedded widget) -- which
    are the likeliest anchors there are, an editor for a hint and a list for
    its menu; parented to the `GtkWindow` it says *Finalizing GtkWindow* for the
    same reason. It is parented to **the window's own content** (`gtk_window_
    get_child`: the form's surface, or the column holding its menu bar), whose
    dispose unparents its children, and the rectangle is worked out against that
    with `gtk_widget_compute_bounds`, which answers for any descendant. That one
    choice is also why the old restrictions are gone: no layout-manager rule, no
    container-must-be-mapped rule.
  - **A window that closes does not finalise, so a weak reference on the popover
    never tells.** `Form.Close` leaves the window alive for as long as the
    program holds the form, and its children with it; the popover is only
    *unmapped* and `closed` is not emitted, because nothing popped it down.
    Measured: `Closed` never arrived. The job listens to `unmap` as well as
    `closed`, and keeps the weak reference for the window that really is
    finalised.
  - **An anchor that leaves the screen closes the popover**, and that is a
    correctness rule and not tidiness: deleting the anchor while its popover was
    open took the window's focus with it, and GTK's own first-focus walk then
    went into the open popover and asserted (`gtk_widget_is_ancestor: assertion
    'GTK_IS_WIDGET (widget)'`, the old *autohide focus walk* critical from the
    other side). The job connects `unmap` on the anchor and pops down. `Show`
    still seeds a focus on the way in -- `grab_focus`, then a Tab walk, then
    `gtk_window_set_focus`, because a window that has not painted yet takes
    neither of the first two.
  - **No JavaScript runs inside a GTK signal here.** `closed` and `unmap` arrive
    from inside hiding a window or disposing an anchor, and a program's `Closed`
    that deletes something is the `widget_disconnect_tree` hazard. The signal
    marks the job and queues an idle (`job_settle`), which tells the program and
    then lets go; the idle holds a **reference on the job and not a pointer to
    it**, since a freed job's address is handed to the next one. So `Closed`
    arrives a turn after `Close()`, `IsOpen` is false at once, and a `Show`
    from inside `Closed` reopens the same job instead of tearing it down.
  - **The control is held by the job, not by the form.** Strong, invisible to
    the collector on purpose (the `form_hold` bargain), freed on every road: the
    popover closing, the window closing (`unmap`), the window finalised, and
    `bta_popover_cleanup` at teardown, before the context goes. A control put
    elsewhere or taken out while it is shown goes through `bta_popover_take` from
    the top of `bta_container_detach` -- the popover is not a container the
    program ever saw, so detach has no branch for it, and without the call a
    `Close()` followed by `Add()` was *cannot remove from this container* for the
    turn before the idle ran.
  - **A `Show` refuses before it moves anything.** The content comes out of
    wherever it was (`bta_widget_bring_in`, as `Add` does) and a refusal after
    that would leave a control with no parent that its program did not ask to
    lose; options are validated first, and a misspelt one is refused by name.
  - **The suite cannot show a popover on a window that has not painted.**
    `gtk_popover_focus` asserts when the window has no focus at its first paint,
    and a test that opens one on the frame a rectangle appears reads as a bug in
    the runtime; `testPopover` waits for the window's first paint (`Timer.After`)
    in the one place it opens one over a second window.
  - **`bta_slot_first_child` still exists and is GTK's first child.** It was the
    one place a popover's `GtkPopoverContent` wrapper was looked through; the
    wrapper is no longer in any slot, and every walk still starts there so the
    next wrapper has one place to go. `bta_fixed_focus` still skips
    `GTK_IS_POPOVER`: ours are children of the surface now, and a closed one
    that GTK names as the `focus_child` made the walk start after it and find
    nothing left.
- **A popover whose parent has no layout manager keeps the height it was first
  shown with** (2026-12-30). GTK presents an open popover again, when its size
  changes, from `gtk_layout_manager_allocate`; a parent without one has to call
  `gtk_popover_present` in its own `size_allocate`, and `GtkDrawingArea`,
  `GtkLabel`, `GtkImage`, the text views and the lists do not do it for a child
  they did not make. `Widget.Menu` hung its popover from the control, so a menu
  assigned in the `MouseDown` that opens it was 228 pixels tall where 241 were
  needed, and its last item was cut; on a `Button` or a `Panel`, which have one,
  it was whole. It was first written up as GTK's, because a C program did the
  same -- **the C program had the same mistake in it**: parented to a `GtkBox`,
  or with the call added, it is whole. The menu hangs from the content of the
  surface the control is on now (`popup_host` in `bta_menu.c`): the window's, or
  the popover's inside a `Popover.Show`, since an autohide popover closes when
  one that is not its child opens. It is held by the control's wrapper, carries
  the `popup` action group itself, and closes when the control is unmapped.
  `tests/widgets` `MenuWhole` measures it through the X server.
- **A context menu has to walk outwards to be reachable.** A widget that handles
  its own press keeps the event -- a `Button` does -- so a container's `Menu`
  would open everywhere except over its contents. `popup_nearest` walks from the
  widget that saw the click up to the first one with a menu, translating the
  point as it goes. Popup actions live in a `popup` group on the widget, not the
  window's `form` group, so nothing shadows a menu bar action.
- Whether a popover actually *appeared* is not answerable from JS, so the suite
  covers the spec, the dispatch and the lifetime, and the display is checked by
  hand -- a popover is a separate surface, so it only shows up in a **root**
  capture, never in a window one.
- **A menu built from a spec you did not write lands on *your* form.** The three
  are one mechanism seen three times, and the designer's menu bar preview hit all
  of them: `make_item` does `JS_SetPropertyStr(ctx, form, name, obj)`, so a
  previewed `MnuOpen` **replaces** the IDE's own; the dispatch is
  `bta_emit_on(form, name, "Click")`, an ordinary `<name>_Click` property lookup,
  so clicking the picture would have opened a project; and `set_accels` ends in
  `gtk_application_set_accels_for_action`, which is the **application** -- a
  designed form with `<Control>s` in its menu takes Ctrl+S off the IDE. Rename
  after the path and drop the shortcuts (`MenuBar.sanitise`), with `-` between
  the parts: a menu name is a GLib action name, where `_` is refused and `-`
  allowed, as the next bullet explains. The same lookup is what makes it work
  at all: a handler assigned from code is found like any other, which is how a
  menu built at run time gets one.
- **And that assignment is checked now.** `make_item` and `bta_actions_build`
  both looked away from `JS_SetPropertyStr`, exactly as the control loader did
  before `bta_form.c` was fixed: a menu item or a command named `Actions`,
  `Menus`, `Controls`, `DefaultButton` or `CancelButton` bound to **nothing**,
  `MnuActions_Click` never fired, and the form loaded as if all were well.
  Both refuse the form now, saying which item and why. The rule the fix needed:
  **nothing is wired until the name is ours** -- the `GSimpleAction` is built
  *after* the bind, because a refused bind frees the wrapper and an action
  already in the group would hold a handler pointing at freed memory.
- **A name with a space in it aborts the process, and not at the assignment.**
  `make_item` builds `form.<name>` as the detailed action, and GLib's
  `g_menu_item_set_detailed_action` treats that string as an identifier:
  `name: "a b"` ended the program with
  `GLib-GIO-ERROR: Detailed action name 'form.a b' has invalid format` -- an
  abort, not a refusal. Measured from a `.form` whose menu named `a b`, and the
  same for a command. **The rule is GLib's, not the identifier one**:
  `g_action_name_is_valid` refuses `form.M_1` (underscore) and accepts
  `form.M-1` (hyphen), the opposite of a control's name, so `action_name_ok`
  checks the full `form.<name>` before the path is built; a space would have
  been caught by either rule and an underscore only by this one. The shared
  `bta_is_identifier` is for controls (`bta_form.c`), the class index and
  `bta_runtime.c`'s class path, which are all JavaScript identifiers.
- **`Menu` needs the widget to be in a form's tree already.** It names handlers on
  `w->form`, and a widget that has not been added to anything has none -- the
  property setter says so where it is set. Build, `Add`, *then* assign `Menu`;
  which is the `.form` loader's order too. **"Says so" was not true until the
  audit**: the answer was `cannot set property 'MnuX' of undefined` from inside
  `make_item`, and `HeaderMenu` inherited it. Both setters refuse now with the
  same sentence, before building anything.
- **A menu item's action outlives its wrapper, so the wrapper's finaliser has to
  disconnect it.** `make_item` binds `form[name]` to a fresh wrapper, and the
  wrapper owns `mi`; the `GSimpleAction` is held by the group too. Rebinding the
  name -- which `HeaderMenu` does on *every* right click, and which two menus
  sharing an item name do the first time the second is built -- finalised the
  old wrapper and left its action connected to a freed `mi`: the menu bar's
  `form.MnuCopy`, activated after a heading menu reused the name, ran
  `on_menu_activate` on freed memory. `menuitem_finalizer` and
  `action_finalizer` both `g_signal_handlers_disconnect_by_data` now (the latter
  also dropped a reference it never released). The orphaned action does
  nothing, which is the truth about an item nothing can reach.
  **And the collision itself is refused now**, which is the maintainer's call: a name
  on the form belongs to one thing, so `make_item` reads `form[name]` first and
  refuses a name held by an item of *another* menu, a control, a command or a
  member, pointing at `actions` -- one command, an `{ "action": … }` item in
  each menu. *The same menu* is told apart by an owner (the widget whose
  `Menu`/`HeaderMenu` it is, or the form for its bar) plus the prefix in
  `path`, set around `build_items` in the three entry points, so a heading menu
  rebuilt on every right click and a `Menu` assigned again still pass. Two
  things it found at once: the IDE's canvas menu, assigned to each form tab's
  own canvas, re-published `MnuCvRename` from a second widget -- it is the
  command `ActRenameCtl` now -- and **the designer built a drawn control's
  `Menu` live on the IDE's own form**, so drawing `MainForm.form` had been
  replacing the real tab strip's items. A drawing now keeps `Menu` and
  `HeaderMenu` as a declared note and builds neither (`DRAWN_NOT_BUILT` in
  `forms.js`); the serialiser writes the note back as it does a translated
  caption.
  **`Action` is the third, and it was found from the other side**: a drawn
  control's command is looked up among the actions of the form it is on, which
  is the IDE's, so every button of a project bound to a command the IDE has not
  got threw and was drawn as a grey stand-in -- fourteen of `bintana-project`'s
  `MainForm`, `BtnWelcomeOpen` among them -- and the two it had (`ActNew`,
  `ActOpen`) were bound to the IDE's own commands. It is in `DRAWN_NOT_BUILT`
  now, and `Designer.lendAction` lends the label and the icon from the drawn
  form's own `actions` by `bta_action_dress`'s rule, leaving the loader's
  `__declared` note so a save writes nothing it lent. **Anything a control
  resolves against `w->form` is resolved against the IDE in a drawing** -- a new
  property of that kind wants the same treatment, and `tests/ide`'s `nested`
  phase (`Mandos.form`) is the shape of the test.
  **The property grid has to know it too, or the row lies.** The control
  answers `""` for a note it did not build, so `DRAWN_NOTES` in
  `PropertyGrid.js` makes those rows read `Declared()` and write the note
  (`Designer.setDrawnNote`), and `Action` is a drop-down of the drawn form's
  commands. A **lent** `Text`/`Icon` is not the control's either: the row is
  empty, the command's value is the placeholder and the tooltip names the
  command (`PropertyGrid.lentBy`, which recognises the note `lendAction`
  leaves); emptying a label of the control's own lends the command's back.
  Two things bit on the way. **"Iconic" means an icon the control declared**,
  not one the command lent it a line earlier -- read the lent one as declared
  and emptying `Text` gave back nothing, because the button looked like an
  icon button. And **`restore` rebuilds from a snapshot, not from the root**,
  so a value read off the node passed to `buildSurface` was gone after the
  first undo; `drawnActions` is a getter on `this.root`, and the snapshot
  carries `actions` like it carries `menus`.
  **The commands are edited with `ActionForm`** (*Form > Edit commands...*, `MnuEditCommands` -- `MnuCommands` is the command palette, and taking its name silently replaced Ctrl+Shift+P's handler),
  the menus' shape: a dialog on the spec, applied on OK. A command something
  points at is not deleted, a name another thing on the form has is refused,
  and a rename is the control rename's bargain -- the pointing controls and
  menu items follow (`Designer.eachActionUse`), `X_Execute` and `this.X` move in
  the `.js`, the form is saved and undo is cleared.
  **A stand-in honours `Visible: false` too**, for the same reason from the
  other side: a built control is handed every property and a hidden one drops
  out of the drawing, while a stand-in was handed only its name and geometry --
  so `bintana-project`'s `Plan`, a `Report` the form keeps hidden because it
  only prints, sat on the board under the page that is shown. `Visible` is a
  stand-in row now and lives in the node. Its test closes the tab before
  reopening: **an open tab keeps its designer**, so `openNamed` on it rebuilds
  nothing and an assertion about what the file does on opening passes against
  the bug.
- **GTK4 runs an application's accelerators before the focused widget, so an
  Edit menu took Ctrl+C from every text field.** `set_accels_for_action` is
  resolved in the capture phase: the IDE's `MnuCopy` (`<Control>c`) copied the
  selected *control* as JSON while the user had a word selected in the property
  grid. `yield_to_text` in `bta_menu.c` is the rule now, for every application:
  when a menu item or command whose accelerators include a standard editing key
  (Ctrl+C/X/V/A/Z, Ctrl+Shift+Z, Ctrl+Y) is activated and the active window's
  focus is a `GtkText` or `GtkTextView`, the field's own action
  (`clipboard.copy`, `text.undo`...) runs and the handler does not. A click on
  the item goes the same way -- Edit > Copy copies what has the focus -- and
  `Action.Execute()` does not (`executing`), since code asked for the command.
  The suite cannot send a key; it was measured with `xdotool` on an `Xvfb` with
  a window manager: focus in a `TextBox` copies its text, focus on a button runs the
  handler. **The designer depends on the canvas taking the focus** (`glass.
  SetFocus()` on a click), or Ctrl+C after picking a control would copy the
  grid's text instead.
- **`.titlebar` is a class; `menubar` is only a node.** TitleBar's trick -- wear
  the classes GTK styles its own decoration with -- does **not** generalise.
  `menubar`, `menubar > item` are node names, and no widget an application builds
  is named `item`. Check before designing around it: `./tests/styles.sh` lists
  *classes*, and `menubar` is not in it; `gresource extract <libdir>/libgtk-4.so.1
  /org/gtk/libgtk/theme/Default/Default-light.css` is where the rules are. Some
  themes add a `.menubar` alias and the one inside libgtk does not, which is the
  wrong way round to build on.
- **A `Button` has a floor and a `Label` does not.** Adwaita gives `button` a
  `min-height: 24px` that applies to its **content**, so with a menu bar's 4px of
  padding above and below plus the border, the shortest button there is comes to
  34 -- against a real menu bar's 27. Measured, which is the only way this shows
  up: `Bounds()` reported the content box then, so the button *read* as 24 tall
  while taking 34 (it answers the face, 34, since 2026-11-28). A row of `Label`s with the same padding is 27 exactly.
- **A real menu bar can be measured from Bintana.** The IDE is a form with menus,
  so its window has one; `Bounds()` is in window coordinates and the surface
  starts below the bar, so the Y of the first control **is** the bar's height. 27
  here, against the 28 the IDE's own `.form` was hand-written with -- which is the
  argument for measuring: the hand-written number was already wrong, and on a
  desktop with a larger font it is not one pixel.
- A menu label goes through GTK's mnemonic parser: a `_` eats the letter after it
  and underlines it. `bta_menu.c` doubles it in the labels of a `dynamic` item,
  which are data; any other text that comes from data and ends up in a menu needs
  the same.
- **A popover built on a widget that is in no window works exactly once.**
  `gtk_source_view_get_completion()` builds the completion object and its popover
  on the spot, so `ed.Completion = true` before `container.Add(ed)` gave it a
  surface with no size: one bad render
  (`Trying to snapshot GtkGizmo without a current allocation`) and then
  `gdk_popup_present: assertion 'width > 0' failed` on every attempt after. A
  `.form` never hits it -- the loader parents before applying properties -- and
  ordinary code does, because build-then-add is the natural order. Anything that
  needs a window is attached on `realize`, not in the setter.
- **A maximize from the system title bar is not a maximize GTK knows.** The
  runtime forces `GTK_CSD=0` on Windows, so the button is the desktop's and
  `gtk_window_maximize` is never called: GDK's `GdkToplevelLayout` still says
  restored. Open a menu and its item is selected, a restyle asks GDK for a
  layout, and the window is laid out at its natural size -- still `IsZoomed`,
  no longer filling the screen. `form_sync_maximized` in `bta_controls.c`
  writes the state the desktop set back through GTK, which is what updates that
  layout; `form_set_state` marks the layout it is about to set, so a program's
  own `Maximized` is not presented twice. Full screen clears the mark because
  it owns the layout. Measured on Windows 11 with GTK 4.24.1.
  **Both directions have to be synced, and the restore costs a rectangle.**
  Syncing only the maximize leaves the layout saying maximized after the
  desktop restores, and the next menu grows the restored window to the work
  area (700x500 became 1920x1103). Syncing the restore through
  `gtk_window_unmaximize` reaches GDK's present, which issues `SW_RESTORE`
  unconditionally: Win+Left from maximized restores and snaps in one go, and
  that `SW_RESTORE` threw the snapped window back to its pre-maximize
  rectangle (416x339 instead of 974x1071). So the restored branch reads the
  window's rectangle first and puts it back if the present moved it. Checked
  with a Win32 driver (`WM_SYSCOMMAND`, `SetWindowPos`, a real Win+Left by
  `SendInput`) against a build with and without the workaround.
- **`gtk_widget_is_ancestor: assertion 'GTK_IS_WIDGET (widget)' failed`, once
  per `tests/widgets` run on CI, is GTK's popover focus and not this runtime's
  -- do not chase it here.** `gtk_popover_focus` reads the root's focus and
  passes it to `gtk_widget_is_ancestor` without checking it, and on an
  after-paint that has just unset the focus (`maybe_unset_focus_and_default`)
  the value is NULL: measured in an `ubuntu:24.04` container with GTK 4.14.2's
  symbols, `gtk_widget_is_ancestor (widget=0x0, ancestor=0x...)`. The two lines
  are the same in 4.14.5 and 4.22.5; ours on 4.22 simply does not reach the
  state. `docs/issues/UPSTREAM-gtk-popover-null-focus.md` has the stack, and why
  no autohide popover change would be a fix.

## Properties, serialisation and the designer surface

- **`settableProperties` had the override rule backwards, and a read-only
  property could not be taken away.** The walk collected a name if *any* class
  in the chain had both accessors, so a subclass's getter-only declaration was
  skipped and the base's setter was offered, serialised and loaded anyway --
  exactly the `Popover.Visible` the old control had to refuse -- the class is gone and the rule is not. It is the boundary
  `Widget.Member` already walked: **the most derived class that declares a name
  decides whether it is settable**, tracked with a `seen` list rather than a
  check on the result. `forms.js`, and the general fix rather than a special
  case for one class.
  **And a `__` name is skipped, because it is a note and not a property.** The
  runtime's notes (`__declared`, `__children`, `__menus`, `__actions`) became
  accessors on `Widget.prototype` when the strict-checks cleanup moved them off
  the wrapper, and `__declared` is the one with a setter -- the loader and
  `rad.js` both write it -- so the getter/setter walk found it and the property
  grid offered it for editing. Stated as a prefix and not a list of four, so a
  note added later is skipped for free.
- **The walk that answers which properties a control has was the most
  expensive thing in the runtime, and it is cached now.** It asked for a
  descriptor for every name of every prototype in the chain -- 87 of them for
  a `Button` -- and **233 microseconds a call**, measured: the property grid
  takes it on every selection and the serialiser on every control of every
  save. The answer is **cached per prototype**, and the cache is **validated
  by the number of names the prototype has**, so a member added or removed
  rebuilds the entry and a prototype that did not change costs one array.
  Measured over 20000 calls: 4650 ms -> 1222 ms, **233 us -> 61 us**; and
  the serialiser over a form of twenty controls went from 7.7 ms to 4.9 ms.
  **The rule the cache must not break is the one above**: the most derived
  class that declares a name decides whether it is settable, so *every* name
  is marked seen and not only the settable ones -- the cached entry keeps
  both, the names and which of them are settable.
- **A benchmark that runs several variants in one process measures the garbage
  collector.** The walk allocates a descriptor per name, so the first variants
  of it left millions of objects behind and the collector's work landed on the
  later ones: the same code measured 4620 ms in one run and 11544 ms in
  another, and **a cache measured slower than the code it replaced**. One
  variant per process, and the numbers agree to a percent.
- **A `Decimal`-valued property was invisible to the serialiser, and
  `savableValue` is where.** The serialiser walks the prototype chain for
  accessors and then filters what it found -- strings, numbers, booleans and
  arrays -- so every object was skipped as "not a plain value". A `Decimal` is an
  object and **is** savable (`JSON.stringify` writes it through its own
  `toJSON`), so `DecimalBox.Value` was not written and a field came back at zero
  with nothing said. `v instanceof Decimal` is the one object that passes the
  filter; a new property holding one needs no other change, and one holding a
  *different* object will be skipped the same way.
- **`GTK_INPUT_ERROR` leaves GTK using an uninitialized `new_value`.** The
  documented way to refuse what was typed into a `GtkSpinButton` is to answer
  `GTK_INPUT_ERROR` from the `input` handler, and it reads a `gdouble` the
  handler never wrote -- measured, the field came out holding a denormal. A
  refusal restores the text itself (`gtk_editable_set_text` on the entry) and
  answers `true`, which is what `DecimalBox` does; the double is only a view and
  the exact value lives in a note, so the handler always has the text it wants.
- **A `DecimalBox` holds what it last committed, and a button beside it reads
  the value before the commit.** `GtkSpinButton` parses its entry in `input` on
  `activate` and on focus-out, not on every keystroke, so a person who types
  `1234` and then clicks a button that does not take the focus still has
  `0.00` in `Value`; `Text` renders that note too, not the entry buffer, and the
  typed text is lost on the next render. `Change` is the commit, not the
  keystroke. Seen on 2026-11-27 in an expenses application that is not in the
  tree: a button's `Click` read `Value` and got `0.00` while the entry showed
  `1234`. That application went to a `TextBox` read through `Money.Parse`; no
  test holds the behaviour yet. A click on a button that leaves the focus where
  it was is not a commit.
- **A `Toast` lives in an overlay every window has, not in a `Popover`.**
  `build_form` makes the window's child a `GtkOverlay` (the stage) whose main
  child is the surface (`w->slot`) and whose one overlay is `w->toast_box`,
  hidden while empty. A first version over `Popover` was written and taken out
  before landing: a popover is a surface of its own whose point is taken once,
  so it stays where it opened when the window is resized, and it wears the
  popover's frame rather than a toast's. The price is that **the window's child
  is no longer the surface**: a form with menus makes a column -- the bar, then
  the surface -- the stage's main child, and the toast layer stays over both
  (`bta_menus_build`). `DragToMove` is a gesture on the window and does not
  care, though its comment and the first paragraph of `build_form`'s still say
  "the window's child is the surface and nothing in between" -- written before
  the stage. One toast per window, the newest replaces the words and the timer
  (3 s, 6 after `Error`, `0` until closed), and the action runs on its button
  only. `testToast` in `tests/widgets` holds the show, the replacement, the
  action and the expiry.
- **A `ColorButton`/`FontButton` reports its change on GTK's own time.** A
  flag raised around filling the property grid (`PropertyGrid.updating`) is back down by the
  time the signal arrives, so filling the grid arrived in `applyEditor` anyway --
  three entries onto the undo stack and a form marked dirty that nobody touched.
  Invisible for as long as every tab switch rebuilt the surface and threw the
  stacks away. The fix that does not depend on timing: **an edit that changes
  nothing is not an edit**, checked against what the property already is.
- **A widget's state dies when you reassign what it holds.** Moving one
  `SourceEditor` between notebook pages meant `Editor.Text = state.text` on every
  switch, and GtkSourceView drops its undo history when the buffer is replaced:
  the text came back, the history did not. Anything a widget keeps for itself --
  undo, selection, scroll -- is only kept by *not* rebuilding it. Measured before
  deciding: a `SourceEditor` per tab is ~240 KB (small file) to ~550 KB (78 KB
  file) and 2-4 ms, against 113 MB idle. "Costly" was worth checking rather than
  assuming; a design tree is the expensive one, ~1.5 MB per open form.
- **A control that cannot say *nothing* answers something, and that is a data
  bug wearing a widget's clothes.** A `GtkCalendar` always holds a day, so a
  `DatePicker` answered today for a field nobody filled in and an optional
  `Field.Date` -- which spells the empty date `""` and has always let it through
  -- took a date the program never meant, with no error anywhere. The empty
  state is a flag of ours (`bta-date-empty`) with the calendar left holding what
  it had, so the popover opens on a sensible month; choosing a day ends it, a
  page turn does not and raises no `Change`. **`Calendar` refuses `""`** instead
  of sharing it: a month is drawn with a day on it. `ComboBox` was the last
  one, and is answered the same way, opt-in: `AllowEmpty` keeps a sentinel row
  of `""` at position 0 of the model, which *is* nothing chosen, and every door
  reads the model through `combo_off` so the program never counts it. **GTK
  cannot do it directly**: `GtkDropDown` owns a `GtkSingleSelection` with
  autoselect on, which ignores `GTK_INVALID_LIST_POSITION` (measured: `Index =
  -1` stayed put), and nothing exposes the model to change that. A mutation
  that can take the chosen row away (`Items`, `RemoveRow`) blocks
  `notify::selected` and raises one `Select` for the net change. The popup
  shows the sentinel as a blank first line, which is also how a person undoes
  a choice. Off by default, because `Index = -1` has always meant *moves
  nothing*.
- **`Cursor` is the same rule, arrived at from the other side.** A cursor set on
  an ancestor reaches a descendant only while the descendant has none, and the
  ones that matter have one: the `GtkText` inside a `TextBox` and a `SpinBox`
  and the `GtkTextView` inside an `Editor` all carry `text`, a `LinkButton`
  carries `pointer`. So `cursor_apply` walks `gtk`, `inner` and the editable's
  delegate exactly as `w_set_flag` does. Two things follow that are not
  obvious. **`Auto` restores rather than clears** -- each part remembers what it
  had under `bta-cursor-kept` the first time it is touched, or clearing would
  leave a link with no hand for the rest of the run. And **`Form.Cursor` is not
  a busy pointer for the window**: a child with its own wins, GTK has no way
  down, and that is documented rather than worked around.
- **The names `Cursor` takes are ours, and that is deliberate.** The runtime
  passes vocabularies through when they are the platform's -- icon names, font
  families, `Shortcut`'s accelerators -- and this one does not, because it is
  the only one that is closed *and* abbreviated. It also has to be checked here:
  `gdk_cursor_new_from_name` is documented to answer NULL for a name no theme
  knows and **does not** -- it answers a live cursor for `bogus-name-xyz` --
  so an unchecked typo would be a property that reads back correctly and draws
  an arrow. The table in `bta_widget.c` is the single place the CSS spelling
  appears, and `bta_widget_cursor_options()` builds the drop-down out of it so
  the two cannot drift.
- A `Notebook` whose page is empty -- the IDE hides the editor while designing --
  still absorbs height if it expands, and that shows up as a blank band that
  grows with the window. `setMode` turns its `VExpand` off and leaves `HExpand`.
- **A control may be changed by its own event, and `notify` makes that a loop.**
  GLib holds a `notify::*` (and any `NO_RECURSE` signal, `value-changed`) back while
  its handler runs and repeats it afterwards, so `if (busy) return; busy = true; ...;
  busy = false` protected nothing: `ComboBox`, `Switcher`, `Expander`, `Switch`,
  `Slider`, `SpinBox` and `DecimalBox` never ended. `bta_change_*` raises the inner
  change at once and drops the repeat. `ColorButton` and `FontButton` mute their own
  write, but the repeat comes with the mute off: they compare it with what they put.
- **GTK replaces a text by deleting and inserting, and reports both.** A handler ran
  first with the field empty, and one that wrote from there had its text joined to
  the one arriving (`oneone`). The same text assigned again was two events more, so
  `Text = Text.toUpperCase()` in `Change` never ended. `textbox_write` and
  `ed_set_text` raise one, and none for the text already there. **A test of ours
  passed because of the empty one**: `QuickForm` let go of the chosen row only when
  `Text` was assigned, never when a person typed.
- **`DecimalBox` asked late reads its value back from a double.** `output` is held
  back too, past the guard that says the exact value is set: `900000000000000.07`
  assigned from `Change` was kept as `.00`. It is not read back when the double is
  already the one of the exact value.
- **`switch-page` is not the moment to run a handler, and neither is right after
  it.** GTK emits it before the page changes and from inside the insertion or the
  removal that causes it. `Notebook.Switch` was raised there: `Current` was the
  page being left, assigning it was overruled, and removing the page arrived at,
  every page, or the first one as it was appended was a segfault.
  `g_signal_connect_after` cured those and broke one that worked, a removal from
  the `Switch` of another removal (measured: exit 139). So the signal only marks
  it due, `bta_notebook_hold`/`settle` around our verbs raise it on the way out,
  and an idle raises what a click did. **A new path that adds, removes or shows a
  page needs the pair**, or its `Switch` comes from the idle: late, not lost.
- **`notify::visible-child` is half way too, in a `GtkStack`.** It works out the
  positions, notifies, and tells its pages' model last; a `Switch` raised from the
  notify that took a page out left it announcing positions that were gone, a
  `gtk_selection_model_selection_changed` CRITICAL in every run of the suite with
  every assertion passing. `Switcher` hears the model's `selection-changed`, the
  last thing the change does, connected after so the strip goes first. It is
  weaker than the notebook's idle -- a click's handler still runs inside GTK --
  and keeps `Current = i` raising before it returns with no hold and settle.

## Drag and drop

- A `GtkDragSource` goes in the **capture** phase. A `Button`'s own gesture
  claims the press, so a source in `bubble` never reaches the drag threshold: the
  control would be draggable everywhere except on the controls one drags from.
- **A `Drop`'s point is the accepting widget's, and a scroller's already
  carries its scroll -- so placing a dropped row is a comparison and nobody
  has to measure a layout mid-gesture.** `examples/kanban` appended for its
  first two versions on the belief that it could not be done: `Drop(data, x,
  y)` and `child.Bounds(that widget)` are the *same* space, which is what
  `gtk_widget_compute_point` gives. Measured with a real pointer on a column
  scrolled down -- the drop arrived at `y=168` while the cards above the view
  read `Y: -293, -206, -119, -32` and the ones in it `55, 142, 229` -- so
  adding `ScrollY` is counting the scroll twice. Two more from the same
  sitting, both of which a synthetic `Emit` would have hidden because it only
  asserts our own numbers back: **a hidden child measures 0x0 at the origin**
  rather than keeping its last rectangle, so a walk over children skips what
  is not `Visible`; and **what such a walk must answer is a child's *name* and
  not an index**, since a filter hides rows without taking them out, so the
  third row shown can be the seventh the list holds. Written down in
  `llm/controls.md`'s `Drop` row and in `reference/widgets/Widget.md`, which
  said only `Drop(data, x, y)` while this was being guessed at.
- **A drag that starts from a control cancels its click, and the program hears
  `MouseCancel`.** The source claims the press in the capture phase (which is
  also what stops the click firing at the end), and a claimed sequence makes the
  widget's `GtkGestureClick` emit `cancel` with no `released`. Measured with a
  real pointer on a `Label` with `DragData`: `MouseDown`, `DragBegin`,
  `MouseCancel`, `DragEnd` -- the cancel arrives from an idle, a gesture being
  reset when its widget is hidden or disposed -- and no `MouseUp`. A plain click
  beside it gives `MouseDown`, `MouseUp` and nothing else (`testMouseCancel`).
- **A second finger *ends* a click gesture; it does not cancel it.** Measured with
  a virtual touch screen (`tests/manual/touch/run.sh`): `end`, and neither
  `released` nor `cancel`, while a drag and drop that claims the sequence gives
  `cancel`. `MouseCancel` listens to both (`end` connected after the class
  handler, so a click that did finish has already cleared its mark) and the
  GTK documentation, which names only `cancel`, would have left it silent for
  the commonest case.
- **No drag starts inside a `RowList`, in either phase.** A `GtkListBox` claims
  the press for its own selection, so a card with `DragData` set selects and
  nothing else -- measured with a one-row probe that printed `SELECTED` and no
  `DROPPED`, while the same gesture from a bare `Button` dropped fine. It is the
  VTE shape above seen from the list side. A column of draggable cards is a
  `Scroller` arranged `Vertical`, which claims nothing, with selection
  (`MouseDown` plus a class), filtering (`Visible`) and editing (double click)
  written by hand -- one `On` each, on the card. Found building
  `examples/kanban`, and written down in `docs/widgets.md` under `RowList`,
  where somebody choosing a container will read it.
- **A `GtkDropTarget`'s `enter`/`motion` carry only the point, and `preload` is
  what puts the string beside it.** The data only exists at `drop` unless the
  target preloads it on hover, so `DragEnter`/`DragOver` read it off the target
  with `gtk_drop_target_get_value` -- same `GValue` the drop arrives with, one
  gesture earlier, and `""` on a very early enter rather than holding the event
  back. The alternative is `gdk_drop_read_value_async` per motion, which is a
  callback to marry back to a position that has already moved.
- **A refusing answer has to be strict, and the reason is what a handler that
  says nothing returns.** `DragOver` refuses on `false`, so the check is
  `JS_IsStrictEqual(r, JS_FALSE)`: `KeyPress`/`MouseWheel` can afford the loose
  `JS_ToBool` because their handlers consume by returning `true`, but here the
  refusing answer is the falsy one and `undefined` -- what every handler that
  shows a line and answers nothing returns -- would refuse every drag anywhere.
- **And the refusal lives in `DragOver` alone, although both events answer
  one.** `on_drag_enter` and `on_drag_motion` went through the same helper and
  returned the same *no action*, which is what made *"`DragEnter` refuses
  too"* look true from the code -- and it is not, because GTK's `motion` sets
  the action again a few milliseconds later. Measured three ways with a real
  pointer, dropping on a target that refuses: in `DragEnter` only, the `Drop`
  **arrives**; in `DragOver` only, it does not; in both, it does not. So a
  `false` from `DragEnter` is worth exactly the time until the pointer moves a
  pixel -- and **that time is always zero**, which is what makes it dead rather
  than narrow: GTK raises a `motion` at the *same point* immediately after every
  `enter`, in every gesture measured (`DragEnter card-7 60,0` then
  `DragOver card-7 60,0`), so there is no drop that can land in between. The
  documents said `DragEnter`/`DragOver` in three places and say `DragOver` now,
  and `examples/kanban` had the matching `return false` in its `dragEnter`,
  which is gone for the reason `examples/http`'s file server has no `".."` guard: a refusal
  that cannot fire teaches the next reader the wrong vocabulary. Since
  2026-12-24 the answer is not read at all: `DragEnter` is raised after GTK's walk
  (`crossing_queue`, see `lifetimes.md`), and nothing was lost by it.
- **`drag-end` finishes every drag, so it is the only source-side signal
  connected.** Success and refusal were measured; Escape is GTK's documented
  finish rather than a measured one -- an `xdotool key Escape` mid-drag under
  XTEST did not cancel anything and the drag went on to a `Drop`. Connecting
  `drag-cancel` beside it would answer twice for one failed gesture. And a
  single long `xdotool mousemove` jump made *during* a drag registers nothing
  -- enter/motion only arrived for small stepwise moves, which is also the
  shape of a real hand.
- **A drop is not a leave, and the leave it owes arrives during somebody
  else's drag.** `DragLeave` is documented as *the drag left without dropping*,
  which is true and is half the sentence. Measured with a real pointer: after a
  `Drop` nothing else comes -- five seconds of stillness and no leave -- and
  GTK delivers that target's `leave` at the **next** drag instead, right after
  its `DragBegin` and for a target the new drag never went over:

      Ok Drop card-7 60,60 / Src DragEnd / Src DragBegin / Ok DragLeave /
      No DragEnter card-7

  So a target that lights up in `DragEnter` and puts itself out in `DragLeave`
  **stays lit after a drop**, which is the shape anybody writes first, and a
  program counting enters against leaves is handed one it did not ask for.
  `examples/kanban` is right because `dropOn` calls its own `dragLeave` before
  it moves anything -- a line that looked like belt and braces and is the whole
  of it. Written into the `Drop` and `DragLeave` rows rather than fixed:
  emitting a leave of our own from `on_drop` would make the late one a
  **second** leave for one gesture, and swallowing that late one means keeping
  a flag per target for a tidiness nobody asked for. A drag that leaves without
  dropping, and a drop that was refused, both raise it in their own gesture.
- **The desktop's file drop is a different *type*, not a different value.**
  `AcceptDrop` registers a `GtkDropTarget` for `G_TYPE_STRING`, which is the
  application's own `DragData`; the file manager offers `GDK_TYPE_FILE_LIST` (or
  a bare `G_TYPE_FILE` for one file), and a target that does not name those types
  never sees the drop at all -- it is refused by GTK before any handler runs, so
  there is nothing to debug and nothing in the log. Hence `AcceptFiles` as a
  second property with a second target rather than a mode on the first, which
  also keeps `AcceptDrop === true` meaning what it has always meant in every
  `.form` already written.
- **A dropped file may have no path.** Something on a remote share is a real
  `GFile` whose `g_file_get_path` is NULL; handing its URI over as if it were a
  path fails one line later, in whatever `File.Load` the handler wrote, and looks
  like a bug in the application. Those are dropped, and a drop with nothing local
  in it is refused rather than delivered as an empty list -- a handler called with
  nothing would have to check for it, and every one of them would forget.

## Icons, themes and styles

- **GTK on Windows does not follow the system's dark mode; the runtime does.**
  `libgtk-4-1.dll` (4.24.1, MSYS2 UCRT64) contains no `AppsUseLightTheme`, so
  "as the desktop says" was always light there. `bta_runtime.c`
  (`win_theme_*`) reads `HKCU\...\Themes\Personalize\AppsUseLightTheme` in
  `apply_look`, before `--theme`, so a forced variant saves the desktop's
  real values for `""` to put back. It then listens through
  `gdk_win32_display_add_filter` for `WM_SETTINGCHANGE` with
  `"ImmersiveColorSet"`. The filter only queues an idle, because it runs
  inside GDK's window procedure. It writes `gtk-interface-color-scheme`, and
  `gtk-application-prefer-dark-theme` only on a GTK without it: on 4.20+
  writing `prefer-dark` warns *Use GtkSettings:gtk-interface-color-scheme
  instead*. `tests/widgets`' `ThemeWindows` is listed **before**
  `ThemeForced`: that test forces the other variant in an async tail, and a
  wait in the Windows test was answered by it. That test passed with the
  registry read inverted until it was made synchronous (2026-11-15). The live
  change is not in the suite, since provoking it changes the user's real
  desktop.
- An own `-symbolic` icon is drawn with **fills**: GTK's recolouring forces
  `fill`, and a stroke keeps the colour in the file (black on a dark theme).
- **A headless run does not see the desktop's icon theme.** Under `xvfb-run` GTK
  falls back to Adwaita (1520 icons), while a desktop session runs its own
  theme (the one measured had 2575). So `Application.HasIcon` answers about a theme that is
  not the user's, and `tests/ide`'s walk over every declared `Icon` passes on a
  name that comes out blank on the real screen -- `view-more-symbolic` did.
  **`tests/icons.sh` is how you check one now** -- a console project, so it needs
  no display at all and could not ask GTK even by accident:
  it reads the desktop's theme off the disk, follows what it inherits, adds the
  ~127 symbolic icons GTK4 carries *inside its own library* -- the ones no theme
  directory shows, and the ones easiest to forget -- plus whatever the project
  ships in `icons/`, and reports every `Icon` declared in a `.form` that nothing
  provides. Running the suite on a real display answers the same question by
  putting dozens of windows over whatever the user is doing, which is a bad
  trade and is no longer the advice.
- **A headless run does not see the desktop's *theme* either, and `Style` is the
  half nobody checks.** Which CSS classes exist is the theme's answer, so a class
  the user's theme lacks is accepted, saved into the `.form`, and does nothing --
  the same shape of failure as a missing icon, without even a blank square to see
  it by. `tests/styles.sh` prints what the theme really defines and what each
  class is written for; the node each control is, which decides whether a class
  can match at all, is in [`docs/widgets.md`](https://github.com/getbintana/bintana-docs/blob/main/docs/widgets.md#styling-the-vocabulary).
  **Moving a widget's CSS node is a breaking change for anyone's `app.css`**:
  this tree moved three of them in one afternoon before anything checked, which is
  why `testCssNode` in `tests/widgets` now writes every node down and fails on a
  type that is not in the table.
- **A control whose face is a button wears the theme's button rules from a sheet
  of the runtime's own.** A `ComboBox` is a `dropdown` and what is *painted* is
  the `button` inside it, so `flat` -- which the theme writes as `button.flat` --
  landed on a wrapper nobody sees and did nothing; the same for `DatePicker`
  (`menubutton`), `ColorButton` (`colorbutton`) and `FontButton` (`fontbutton`).
  `runtime/css/base.css` names the path those four need; it is baked into the
  binary like the prelude and loaded *under* every `app.css` (same priority,
  added first: measured, with two providers at one priority the last one added
  takes the rule, so a project overrides it whatever its specificity).
  **The states are copied with the class**, because `flat` is not one rule:
  `button.flat:hover` and `:active`/`:checked` sit beside the rest state in the
  theme, and a rest-state-only rule gives a control that is flat until the
  pointer arrives and then wears the plain button's gradient and frame. The tints
  are `alpha(@theme_fg_color, …)` -- 0.16 and 0.24, the weights that make
  Adwaita light's `#dad6d2` and `#cdc7c2` over `#f6f5f4` -- rather than the
  literal grey, so a dark or high-contrast desktop hovers with its own ink;
  `:disabled`/`:backdrop` need no rule, the base one already beats
  `button:disabled` because a provider above the theme takes the property in any
  state. Measured on an `Xvfb` with `xfwm4`, `tests/probe.sh` on the pixels: at
  rest `srgb(246,245,244)`, the window's own, against a plain one's framed
  `srgb(250,249,249)`; hover `srgb(213,214,214)` against the theme's own flat
  button at `srgb(218,214,210)`; pressed `srgb(198,198,199)`; a disabled one
  stays flat. **What it will not do is guess a colour** -- `suggested-action` on
  a `ColorButton` is still nothing, and that is a rule in the project's
  `app.css`. `tests/styles.sh` reads the sheet with the theme, so
  `ide/modules/Styles.js` says `flat` fits those four and the class chooser
  offers it as its own. (The other road -- putting the class on the face in C --
  would reach the theme's whole `button` vocabulary at once, including the
  states, at the cost of `Style` landing on two nodes; the sheet was the call.)
- **A `Separator`'s declared size is the room, and the rule is the pixel in the
  middle of it -- a shape the runtime owes to GTK, not one GTK has.** In GTK 4
  a `GtkSeparator` draws nothing of its own: `gtkseparator.c` has no measure
  and no snapshot, it is a `separator` CSS node the theme paints over the
  *whole allocation*, so a separator 76 wide is a 76-wide band of border colour
  -- the square everybody draws once. The runtime insets what is *painted*
  through a CSS margin, which GTK applies when it allocates and does not count
  when it measures (`gtk_widget_allocate`, `gtk_widget_adjust_size_request`),
  so a box's cell and a surface's rectangle stay exactly what they were and the
  rule comes out centred. Measured on the IDE's own toolbar and in
  `tests/widgets`: `Width: 12` on a `Vertical` one is a cell of 12 with a
  **1x120 rule five pixels in** -- `Bounds()` answers the *cell* (the room plus
  the rule, which is what the layout gave the control, and what the designer
  needs to select) while the room itself is the rule's own CSS margin -- and
  `Width: 1` is no room at all, the rule filling its box as it always did. The
  theme still decides the rule's colour; `Margin` is one number for all four
  sides rather than CSS's four, which is why the room is the size.
  **And the container cannot stretch it into a band**: the axis across the rule
  is the one a size means room on, and a box fills a child across itself -- a
  horizontal rule in a horizontal bar came out the bar's whole height (28 of a
  44-pixel toolbar). `widget_apply_align` centres a `Separator` on that axis
  wherever GTK is the one placing it -- and it is asked *there*, not in the room
  function, because `Add` re-applies the declared alignment after the attach,
  which undid the first version of this and brought the band back. Measured: the
  same rule loose in a 40-pixel bar is **1x1**, and the room itself is computed
  on arrival (`bta_container_attach`, plus `bta_widget_adopt` for a page
  appended to a notebook, which never attaches) and on every relayout.
- **A hand-written list in a test drifts exactly like a hand-written list in the
  code.** The icon walk was seven form names typed out; by the time anybody
  looked the IDE had eleven forms, and `ColumnForm`, `PoForm`, `ProjectForm` and
  `SearchForm` had never had an icon checked -- `ColumnForm` was declaring
  `view-table-symbolic`, which is in no theme the suite was checked against and not inside GTK either, so
  the dialog came up with no icon and the suite was green. AGENTS.md even
  described the test as walking *every* `.form` under `ide/`, which is what it
  does now: `Directory.List` the directory. A test about files that names its files is
  the same mistake `EventNames()` retired for widget types.
- **A `.form` names one icon; code picks the first of a list that resolves.**
  Moving a control from code into the file quietly drops its fallback — which is
  how the IDE's tab-strip button came out blank, since `view-more-symbolic` is
  not on the desktop it was checked on and nothing said so. `tests/ide` now walks every `.form`
  under `ide/` and checks each declared `Icon` against `Application.HasIcon`.
  **And the names the IDE's own forms declare are the `-symbolic` spelling**,
  because the full-colour legacy ones are not on every desktop: `edit-find`,
  `go-up`, `document-new` and `applications-development` are Fedora's
  `AdwaitaLegacy` and Ubuntu's Yaru, and the Adwaita a bare runner falls back to
  ships only the symbolic set. Sixteen icons drew blank on the runner and every
  one of them was fine on a desktop with the legacy icons -- which is what walking every `.form` is for.
- `gtk_icon_theme_has_icon()` promises more than the theme delivers: it can say
  yes and hand back its `image-missing`, or an SVG that renders to nothing (art
  outside the frame, no `viewBox`). `bta_icon_available` renders it at 16x16 and
  looks for ink; on a button with no text the difference is a blank square.
- `Background` on a `Button` needs `background-image: none`: the theme's gradient
  is an image and would cover the colour. `widget_styles_apply` does it.
- **Two stylesheets, and the order between them is the whole design.**
  `<project>/app.css` loads at `PRIORITY_APPLICATION` and carries the classes
  `Style` names; the per-widget `Background`/`Foreground`/`Font` sheet loads one
  above it, so the by-hand exception still wins where it is used. Equal
  priorities would have left the winner to the order the providers happened to be
  added in -- both write single-class selectors, so specificity does not separate
  them. A test that only round-trips the property sees none of this: `testStyleSheet`
  measures a label wearing `.t-big` against a bare one, which is the only thing
  that can tell "the sheet was loaded" from "the property remembered a string".
- **An image in memory is a verb, not a property.** `Picture.LoadBytes(bytes)`,
  `Image.LoadBytes(bytes)`, `Painter.Image` taking a string *or* `Bytes`, and
  `DrawingArea.ToPng()` answering `Bytes` -- the circle `Http` (which answers
  `Bytes`) and `File.LoadBytes`/`SaveBytes` left open, which used to be crossed
  with a temporary file. Verbs because a property here promises the designer can
  edit it and the `.form` can carry it, and a megabyte of JPEG is neither; the
  `File` properties stay, and the old rule holds -- last source wins, so bytes
  clear `File` and `Icon`. **The painter's image cache is the path's alone**: a
  freed buffer's address can be handed out again, so a cache keyed on bytes
  would eventually paint the wrong picture. Measured cost of that choice: 2.7 ms
  a call against 0.045 ms cached, for a 640x480 PNG.
- **`Picture.Fit` is kept apart from GTK's `content-fit`, which a zoom
  borrows** (`PIC_FIT_KEY`, `picture_fit`). The getter read the widget, and
  `picture_apply_zoom` set `FILL` there: after `Zoom = 2; Zoom = 0` the picture
  was stretched and `Fit` said `"Fill"`, which the serialiser then wrote.
  While zoomed the fit is `SCALE_DOWN`, not `FILL`: the picture cannot shrink,
  so its allocation is never under the zoomed size and nothing scales -- but
  given *more* room it is drawn at its zoom in the middle instead of stretched.
  That is what lets `examples/viewer`'s picture `Expand` in a `Vertical`
  `Scroller` (the whole view for `Fit`, centred while zoomed); in the default
  `Fixed` slot a picture sits at the top left at its minimum, and with the zoom
  off that minimum is nothing -- `Cover` drew a 32-pixel square. Measured by
  eye on Xvfb; the suite asserts the `Fit` half (`Picture`).
- **A `RowList` is its own scrolled window, and in a popover it asks for one
  row.** `build_rowlist` wraps the list box in a `GtkScrolledWindow` without
  propagated natural height, so with no `Height` its natural height is its
  minimum: `examples/composites`' suggestion list showed one row and a
  scrollbar from the day the popover became a verb and its `Height: 200` was
  left behind. And a `Width` on a `Fill` axis is no floor (`layout.md`), so
  `ChoiceList`'s 360 did nothing beside `HAlign: "Fill"` -- `MinWidth` is.
- **Clearing `Image.Icon` has to clear `IMG_NAME_KEY` too**, which it did not:
  `bta_image_set_icon` leaves the name on the widget and hooks the icon theme so
  the icon survives a change of theme or scale, and that name outlived the
  `File` that replaced it -- so the next theme change put the old icon back over
  the picture. Invisible until something else was shown.
- **Neither GTK setting answers "is the desktop dark".** `gtk-theme-name` is
  `"Default"` under Adwaita and `gtk-application-prefer-dark-theme` is `false`
  under `GTK_THEME=Adwaita:dark` -- both measured -- so `Widget.Dark` is derived
  from `gtk_widget_get_color()`, the ink really being drawn, which is what
  `Painter.Dark` always did and is now the same function (`bta_widget_dark`).
  Two traps around it: **an unrooted widget has no resolved style** and answers
  white in every theme, so the fallback is the application's first window; and
  the `GtkSettings` the `ThemeChange` handlers hang off outlives every window,
  so they go through `bta_widget_watch` or they fire on a freed form. **Inside
  the settings' `notify` the colours are still the old ones** -- measured on
  GTK 4.22 once `Application.Theme` made the round trip testable: `Dark` read
  there answered the ground being left, mapped window or not. GTK re-resolves
  the CSS in the frame's layout phase, so `ThemeChange` is raised from the
  second tick after the change (`theme_tick`), once per change however many
  settings moved. And from 4.20 **`gtk-interface-color-scheme` is what
  decides** and what a desktop moves through the portal; the form listened to
  `prefer-dark` and the theme name only, and heard nothing.
  **The state of a control is not its ground** (`ink_undimmed`): the theme
  writes a disabled control and one in an inactive window in a mid grey (0.57
  of a threshold of 0.5), so a disabled `Button` answered dark on a light
  desktop, and on Windows every button of a hidden window did, since hiding
  makes it inactive (`BACKDROP`). The ink is asked of a saved style context
  with those two states off. That node inherits from the widget's own, dimmed
  as it is, so an ink no rule gives is found with a rule of the lowest
  priority and asked of the container.
  **The fallback is `bta_style_root()` and every reader of the ink goes through
  it**, which is the whole of what it is for: `Widget.Dark` had it and
  `Painter.Foreground` did not, so a `Chart` built for a document and saved with
  `Save()` came out with a white title, a white legend and white axis labels over
  a transparent ground -- the slices and bars drawn correctly, so it reads as a
  chart without words rather than as an error, and `Save` is exactly the call
  that needs no window. Every caller had to write `Foreground = "#222222"` to
  avoid it. **A control *inside* a window that is merely hidden was measured
  drawing correctly**, so the condition is *in no window* and not *in no shown
  window*; and a **console project has no theme to ask at all** (no GTK
  settings, no window), which is not a hole in the fallback but the truth -- a
  document drawn there has no theme in it, which is what `lib/report` already
  means by pinning `INK = "#000000"`. **And the theme's ink is not paper's ink**:
measured with `GTK_THEME=Adwaita:dark`, the same chart saved with no window comes
out with *light* text, which on a white page is the original bug back. The
fallback answers "what would this look like on screen", which is right for a
control; a program drawing for paper pins its ink, as `lib/report` does and
`bintana-zabbix` does for its charts.
- **`Application.HasIcon` renders and looks for ink**, so it already answers "will
  this draw" and not merely "does the theme have it" -- which is why the palette's
  fallback chains work at all on a desktop whose symbolic icons are positioned
  with a `transform`. What it cannot do is invent a fallback: a name with nothing
  behind it comes back `""` and the button is *empty*. That is what
  `color-select-symbolic` did to the palette's `ColorButton` here -- embedded in
  GTK, overridden by the desktop's theme, blank -- and the fix is a drawn icon behind it,
  not a cleverer lookup.
- **A leading comment can make a valid SVG unreadable.** gdk-pixbuf decides a
  file is SVG by looking for `<svg` in its first bytes, so a header comment long
  enough to push the element past that window loads as *"Unrecognized image file
  format"* with nothing wrong in the file. `tools/bintana-ide.svg` keeps one line
  above the element and everything else inside it. The renderer under it is
  glycin now, which is also the one that ignores `transform` (see the icon note
  above) and which rejects `--` inside a comment where a browser would not.
- **A Pango context holds font sizes in device units, not points.** Reading the
  theme's font from `gtk_widget_get_pango_context()` and showing it reported
  11pt as `14,67px` -- the right font in the wrong unit, and one the user never
  chose. `GtkSettings:gtk-font-name` is the desktop's own spelling, in points.
- **Numbers written into CSS need `g_ascii_formatd`.** GTK calls `setlocale()` at
  startup, so `%g` writes `11,5` on a machine like this one and CSS silently
  ignores the rule. The colours are safe because `gdk_rgba_to_string` is
  locale-independent; anything formatted by hand is not.

## Focus, keys and gestures

- **`has_focus` is false while the toplevel is inactive, and `Focused` is not
  that question.** `gtk_widget_has_focus` is the *global* input focus;
  `Focused` is the focus controller's `contains_focus`, "the focus is somewhere
  inside this control" -- which on a `Form` is also whether the window is the
  one the user is in. On a display with no window manager -- which is what
  `tests/run.sh`'s `xvfb-run` is -- a window is inactive until the display
  focuses it, so `Focused` says `true`, the window's focus widget is the view,
  and `gtk_widget_has_focus` still says no. Measured with a print in
  `ed_show_completion`: `active=0 view_focus=0 can=1 window_focus=view`.
  **`gtk_source_completion_show` refuses on exactly that, silently and with no
  return value** (it is `void`), which is why `SourceEditor.ShowCompletion()`
  answers whether it *asked*: poll it until `true` and the machinery has the
  state it needs. A dialog shown and closed earlier leaves the suite's window
  unactivated on such a display, and only the display's own time gives it back.
  **On some displays it never comes back**: CI's `xvfb-run` was measured with
  `visible=true focused=false` on every turn of a six-second poll, so the
  library cannot be asked there at all -- the completion round trip in
  `tests/widgets` skips with that sentence, and no program can do better: the
  library has no show that ignores the focus, and `xvfb-run` starts no window
  manager to give it. The runtime is not the one refusing.

- **`Focusable` reaches `inner` and the editable's delegate, and the *getter* has
  to ask the same three.** A `TextBox`'s focus sits on the `GtkText` *inside* its
  entry and an editor's on the view inside its scroller -- the same *contains*
  rather than *is* that `Focused` reports -- so `gtk_widget_child_focus` walked
  past the unfocusable outside straight into the focusable inside. `w_set_flag`
  reaches `inner` and, for a `GtkEditable`, its delegate. Found by a tab-order
  test expecting Tab to skip a `TextBox`.
  **The getter was left reading `w->gtk` alone, which answered `false` for every
  `TextBox` in the tree** -- in GTK4 the outside of an entry is not focusable at
  all, the `GtkText` inside is -- so a property that read back wrong *worked*, and
  that is a bug only whoever asks it a question can find. The question arrived
  years later: the designer's tab-order dialog lists the children Tab can reach,
  listed the buttons and skipped every field. `widget_focusable` is the three
  widgets the setter writes, asked in one place.
- **A widget that claims a gesture sequence cancels every other gesture on it,
  in either phase.** Not only the bubble-phase problem the drag source has: VTE
  claims the press for its own text selection, so the `GtkGestureClick` that made
  `Terminal.LinkPattern` work saw `pressed` and then *never* saw `released` — in
  capture too, because claiming is not about ordering. Something that needs both
  halves of a click on a widget that handles its own has to be a
  `GtkEventControllerLegacy`, which has no sequence to lose. It gets surface
  coordinates rather than the widget's, so the point goes through
  `gtk_widget_compute_point`.
- **A `GtkText` claims the key press and lets the key release through**, so
  `KeyPress` and `KeyRelease` are not two views of the same keystroke. Bubble
  phase gives the focused widget first refusal, and for a printable key on a
  `TextBox` the press *is* the typing, so it is claimed; the release is of no use
  to the entry and arrives. Measured: `b` -> release only; `F5` and `Escape` ->
  both. Do not "fix" the missing press, and do not pair the two halves of a key on
  anything that edits text.
  **Return is claimed like a printable key, and that is what keeps a multiline
  box from hearing it**: with a `TextEditor` focused, neither plain Return nor
  Ctrl+Return ever arrived as a `KeyPress` (measured; the release did, and
  Ctrl+Return had already written a line in the view). **And a control's
  `Shortcut` does not fire while a text view has the focus either**: an `F5` --
  which nothing consumes -- reached the editor's own `KeyPress` and did not
  activate a button whose `Shortcut` was `F5` in the same window, while the same
  key activated that button with the focus on the button, on the form, or in a
  window with no text view in it at all. So a box with a body commits by its
  button -- the IDE's Changes panel is what measured it -- and catching
  Ctrl+Enter *inside* a text view is a runtime feature and not a handler.
- **`GtkButton` does not claim its press, so `DragToMove` drags a window from a
  button.** The gesture is on the window, in the bubble phase, and moves only
  past the drag threshold -- `GtkWindowHandle`'s own recipe, which has no rule
  about its children either; a header bar's buttons are dragged by the same way.
  A click on the button is still a click (no move, `Click` raised once) and the
  drag raises no `Click`, released off it. What does claim is text: a drag in a
  `TextBox` selects and the window stays. Measured in `testFrameless`, which
  expected the button to stop the move and was wrong.
- **With no window manager, `gdk_toplevel_begin_move` still moves the window**:
  GDK's X11 backend emulates the move when nobody answers `_NET_WM_MOVERESIZE`,
  so under the suite's bare `xvfb-run` an `xdotool` drag lands where it was
  dragged (+60,+40 for ten steps of 6,4). That is what lets `testFrameless`
  assert the move rather than the flag. The function is `gdk_`, not `gtk_` --
  `GdkToplevel` is the surface's interface.
- **`Background` takes what `gdk_rgba_parse` takes, and that is not CSS's
  `transparent`.** A see-through window (`Decorated: false` for a clock) is
  `"rgba(0,0,0,0)"`; `"transparent"` is refused as *not a colour*. **That the
  desktop then shows through is not verified.** On an Xvfb with
  `xfwm4 --compositor=on` the window's corner read `srgb(0,0,0)` -- which was the
  root window's black and proves nothing -- and over a light root image the same
  window showed a black square: the window paints nothing, and something between
  it and the screen does not blend (that xfwm4 on llvmpipe, or GDK not taking an
  ARGB visual there). Settle it on a real compositing desktop before relying on it.
- **And it reads back as it was written** (2026-11-29). The setter keeps
  `gdk_rgba_to_string`'s spelling for the style sheet, and the getter answered
  with it: `#e01b24` came back `rgb(224,27,36)`, `white` came back
  `rgb(255,255,255)`, and every form the designer saved rewrote every colour it
  had (examples/i18n). The written text is kept beside it on the widget
  (`bta-bg-written`/`bta-fg-written`) and answered first; the parsed one still
  makes the CSS.
- **A `ListBox` kept nothing chosen through new `Items`** (2026-11-29), where a
  `ComboBox` kept its `Index`: `listbox_set_items` clears and refills, and the
  selection went with the rows. It now notes the chosen row's index and selects
  that row again when the new list has one, with the two selection handlers
  blocked -- a setter raises no `Select`. Found because the property grid's list
  editor assigns `Items`, so a list edited in the designer lost its declared
  `Index`.
- **A `Toast`'s ground is the theme's `osd`, and red is not for it**
  (2026-11-29). The panel wears `osd` -- Adwaita's dark, translucent grey, which
  is the theme's and stays -- and `.Error()` (now `AsError()`) gave the label `error`, a red made
  for a light page: examples/notify's error toast could not be read, the
  buttons under it showing through the letters. An error is now
  `dialog-error-symbolic` before the words, which keep the `osd` colour the
  theme answers for. `testToast` asserts the icon and the label's style.
- **`gtk_icon_theme_add_search_path` only appends, but the list can be set
  whole** (`Application.IconFolders`, 2026-11-29). The runtime adds the
  project's and its libraries' `icons/` at start; a program that shows another
  project's forms -- the IDE -- had no way to add that project's, and the walk
  had concluded a folder could never be taken out again. GTK 4 has
  `gtk_icon_theme_set_search_path`: the first assignment notes the search path
  as it was (`icon_base`) and every assignment is that plus the new list, so the
  order -- the desktop's, the project's, then these -- never lets a program
  shadow the desktop's icons. `testIconFolders` adds an SVG and takes it out.
- **A `Message` window is titled with `Application.Name` through the
  catalogue** (`bta_message_show`, 2026-11-29). The IDE's name is the msgid of
  its own window's `Text`, so the window said "IDE de Bintana" and its messages
  "Bintana IDE"; a name nobody translated is itself. `testMessageWindow` finds
  the window by the translated title.
- **A `Button` ellipsizes on request** (`Ellipsize`, 2026-11-29). Its natural
  width is its words, and in a `Fixed` that is the width it gets: a timestamped
  file name in examples/camera's link widened the window eleven pixels past the
  form. `button_rebuild` applies it to whichever label the face has -- the
  button's own, or the one beside an icon -- both ways on every rebuild, since
  `gtk_button_set_label` keeps the label it already has. `ToggleButton`, which
  shares the functions but not the table, has the row too.

- **A `Shortcut` of `space` never fires, the same as `Return`.** `GtkWindow`
  binds space to `activate-focus` and Enter to `activate-default`, and its own
  bindings take the key before the global shortcut controllers the window
  collects from its controls. Measured 2026-11-28 with two non-focusable
  buttons, `space` and `s`: `Form_KeyPress` heard both, `s` pressed its button
  and `space` pressed nothing -- with no focused widget at all, so the binding
  claims the key while doing nothing with it. `examples/stopwatch` had shipped
  with `space` as Start and its space bar was dead; its key is `S` now and the
  `Shortcut` description says so. Not worked around: catching space in the
  capture phase would take it from a focused `TextBox` or list row too.

## Pictures

- **A `Picture` built in code and put in a box comes out 0 × 0.** GTK's
  picture can shrink to nothing and asks for no room of its own, and a
  `Panel` lays its children out at their size, so `examples/viewer`'s
  thumbnail strip was four pictures with `SourceWidth` 128 and `Bounds()`
  `{Width: 0, Height: 0}` -- `MinWidth`/`MinHeight` did not change it. Giving
  each one its `Width` and `Height` did. A picture in a `.form` that `Expand`s
  never meets this; one that is a thumbnail has to say how big it is.

## Editors

- **A GTK class handler that sets state runs after a plain `g_signal_connect`.**
  `GtkTextBuffer`'s `changed` is `RUN_LAST`, and its class handler is what
  raises the modified flag, so `Change` connected the ordinary way read
  `Modified` as false on every keystroke -- `examples/editor`'s title asterisk
  was one edit late, and the self-test caught it. `bta_text.c` connects
  `g_signal_connect_after`; `tests/widgets`' `SourceEditor` reads `Modified`
  inside the `Change` an `Insert` raises (red with the plain connect, measured).
  `CanUndo` is a different matter and stays a turn late: the undo step closes
  after `changed` has finished, so `Timer.After(0, …)` is still the answer there.
- **A menu item or an action of the `.form` is a bare name in the form's methods**,
  as a control is. One in a menu assigned from code is not in the `.form`: it is
  `this.MnuX`, and the bare name is a `ReferenceError`.
- **`gtk_text_view_scroll_to_iter` on a view with no allocation does nothing, and
  says nothing.** A tab that was just opened has not been laid out yet, so
  revealing a match through an iter leaves the selection right and the view
  somewhere else -- which reads as the jump being wrong rather than early.
  `scroll_to_mark` keeps the request and carries it out on the frame there is one,
  so anything that scrolls right after building or switching a view has to go
  through a mark. **`Editor.Select` and `GotoLine` both do, and the second one
  only since somebody called it from a third place.** This entry used to end
  "`GotoLine` predates this and is called where a frame has already passed",
  which was true of the two callers it had -- a traceback clicked in the log and
  the find bar, both inside a tab already on screen -- and false the day the
  events page opened the `.js` and jumped to the handler in the same turn. The
  symptom is the one this whole entry is about and it is easy to misread: the
  cursor is on the right line, the view is at the top of the file, and nothing
  anywhere says so. **The rule has no exceptions worth writing down**: if it
  scrolls, it goes through a mark.

  It was **not assertable** while an `Editor` answered where its *cursor* was
  and never where it was scrolled to; `ScrollY` exists now -- asked for by a
  diff viewer and not by this -- and `tests/widgets` (`EditorScroll`) asserts
  the jump. One thing that test had to learn and anything reading a scroll has
  to know: **the mark is honoured on the next frame**, so `ScrollY` on the line
  after `GotoLine(n)` still answers where the view was. Assigning a scroll is
  immediate; asking to be shown a line is not.
- **`GtkSourceSearchContext`'s `occurrences-count` is filled in by a background
  scan and answers `-1` until it lands.** Same for `get_occurrence_position`. A
  find bar built on either shows "12 matches" some frames after the search, and a
  test can only wait and hope — which is the shape of every flaky test this repo
  has had. `Matches`/`MatchIndex` walk the matches with
  `gtk_source_search_context_forward` instead: synchronous, exact, assertable, and
  unmeasurable on a source file.
- **`gtk_list_box_get_selected_row` is no answer in `SELECTION_MULTIPLE`.** It is
  the row the last gesture touched: `NULL` after a `select_all`, and a row that
  is *not* selected after an `unselect_row` of it (measured on GTK 4.22). So
  `Index`, `.Text` and `Activate()` walk the rows looking for
  `row_is_selected`, in `ListBox` and in `RowList` (whose `Index` asked GTK, and
  answered `-1` with every row selected).
- **GTK raises `row-selected` *and* `selected-rows-changed` for a row chosen, in
  both modes.** The notes here said the first was for one row and the second for
  several, and only the second handler looked at the mode, so with `MultiSelect`
  every choice raised `Select` twice (2026-12-27). Only the second is heard now.
- **`Select` is said when the selection goes empty too, and by one mechanism.**
  Measured (2026-12-28): of `Index = -1`, `Clear`, a row removed, a filter and a
  branch closed, `ListBox` said none, `RowList` some with `MultiSelect` only,
  `TableView` and `TreeView` the assignment alone, `ComboBox` all: a button enabled
  from `Select` stayed enabled on nothing. GTK says those from inside the removal
  or not at all, so a verb that may take rows away stands between
  `bta_select_hold` and `bta_select_settle` (`bta.h`), and the outermost settle
  raises one `Select` when the number selected moved. A branch the person closes
  has no verb around it: `bta_select_left`, from the model's `items-changed`, asks
  again from an idle. **A table has two places that make its selection model**, and
  `table_watch_selection` is what both call. A new verb that takes rows away needs
  the pair; `SelectWhenEmptied` asks every class, verb and mode.
- **`gtk_list_box_select_row` adds a row where several are allowed**, and
  `Index = n` and `Key` used it: the assignment left the others chosen and read
  back the first of them. An assignment goes through `bta_list_box_select_only`,
  which clears the others with that signal blocked, so the one `Select` sees
  the selection made; `Select(index)` is the verb that adds. The first list to
  have this right was `TableView`.
- **Enter activates the row under the toolkit's cursor, which Ctrl and the arrows
  move without selecting**, in `GtkListBox` (it adds the row to the selection)
  and in `GtkColumnView` (it leaves the selection alone): `Activate` carries no
  row, so `Index` named the first of the old ones. The handlers of `row-activated`
  and `activate` leave that row alone selected before they emit
  (`bta_list_box_activated`), not under Ctrl or Shift -- asked of the keyboard
  device, since neither signal carries an event. `ActivateByHand` drives it.
- **A row that leaves with the focus in it sends the focus to the next control**,
  at the window's next frame, and a `GtkListBox`, a `GtkListView` or a `GtkColumnView` that
  receives it selects a row: refilling one list raised `Select` in the list
  beside it. So the focus is moved *before* the row goes: `bta_list_box_row_leaving`
  (to the row that takes its place, focused and not selected, or to the box) and
  `bta_list_view_focus_lend`/`_back` in `TableView` and `TreeView` (also around a
  branch closed from code). In a `RowList` that is a `LostFocus` of
  the program's inside `RemoveRow`, `Clear` and `Delete`, so each asks again
  after it. **A `GtkListBox` holding the focus itself ignores the arrows**, which
  move from a row -- and `SetFocus` leaves it there: `on_list_move_cursor` starts
  them from the row selected, or the first (`ListKeepsFocus`, 2026-12-27).
  `TableView` and `TreeView` keep the keyboard's place apart from the selection, on
  row 0 of a list just filled, so `SetFocus` moves it to the row selected first
  (`bta_list_view_focus_selected`; GTK 4.12, on 4.10 the place is GTK's own).
- **Tab into a `GtkListView` or a `GtkColumnView` has to be answered before GTK
  picks a row**: the `enter` of a focus controller comes with the focus on another
  one, and says nothing of whether a press brought it. Neither class can be
  derived from, so their `focus` is wrapped, for the views marked
  (`bta_list_view_focus_init`). `TreeView` had GTK's default tab behaviour, a stop
  per row and the last one with Shift+Tab; it is `GTK_LIST_TAB_ITEM` now, as
  `TableView`.
- **Tab through a `GtkListBox` selects**: GTK stops at every row and chooses the
  one it stops at, so crossing a `RowList` left the last row chosen. The class's
  `focus` is wrapped for our lists (`on_list_box_focus`): the controls the rows
  hold are the stops, and a list with none is one. No row has the focus then, and
  **GTK's arrows start from the last row that had it** -- from nowhere, if none
  did -- so `on_list_move_cursor` gives it to the row the control is in first.
  GTK enters no row before the list has been laid out: a test of this waits for
  that (`ListTab`, 2026-12-28).
- **There are two editors now, and which one a name means matters.**
  `SourceEditor` is GtkSourceView (`bta_editor.c`) and `TextEditor` is a plain
  GtkTextView (`bta_text.c`); the shared half -- `Text`, `Line`, `Column`,
  `Offset`, `LineOf`, `OffsetAt`, `Selection`, `Modified`, `ReadOnly`, `Wrap`,
  `CanUndo`/`CanRedo`, `GotoLine`, `Select`, `Insert`, `Append`, `Clear`,
  `Undo`, `Redo`, `Change`, `Cursor` -- is
  an abstract `Editor` both inherit, because a `GtkSourceView` *is* a
  `GtkTextView` and the code was already written against the base class's API.
  The IDE's code tabs are `SourceEditor`s; `PoForm`'s translation boxes are
  `TextEditor`s and used to be the source editor with `Language = ""`,
  `ShowLineNumbers = false` and `Wrap = true` -- which is what the plain one now
  is by default, and the reason it exists.
- **`Format` is a reindenter, not a pretty-printer, and the difference is the
  whole of its safety.** It rewrites the leading whitespace of a line and
  nothing else: no reflow, no wrapping, no opinion about the spaces inside a
  line. The scanner knows a brace inside a string, a comment, a template
  literal or a regular expression is not a brace; a line that begins inside a
  block comment or a multi-line template is copied untouched, and so is one
  whose state cannot be attributed. The `/` heuristic is the only guess:
  after a value it is division, after an operator or a keyword that expects an
  expression it is a regex, and a line that begins with `/` is taken as a regex
  when it has a closing slash -- a division continuation such as `/ 2;` has
  none.
  **The depth is a stack of delimiters and not only braces.** A call's
  arguments, an array's elements and an object literal's properties each get a
  level, and a closer aligns with the line that opened it: `});` goes with the
  line the call and the literal share, and `}}` with the outer block. Two
  delimiters opened on one line add one level, as `foo({` does, and the second
  one is remembered for its closer. A line that begins `name:` is left at its
  depth, because in this codebase it is an object's property far more often
  than a label.
  **A case body is a level deeper than its case, and a nested switch adds its
  own.** The case stack remembers the depth of each switch body and the block
  a case line opened, so `case 1: {` is not indented twice and a `} else {`
  inside a case body stays with its `if`. A case line's colon has to be at the
  line's own level: `case "=":` is a label and `default = 1` is not.
  **A line that continues a statement keeps an indent deeper than the
  depth.** The depth is the delimiters open, and it knew nothing of a body
  with no braces (`for (...)` and its one line), an operator left at the end
  of a line or arguments aligned under their parenthesis: it put each at the
  block's depth. Format on a copy of `examples/contacts` dedented the body of
  a braceless `for` that was right. The sign is the last character of code on
  the line above (`IndentState.last`, outside comments and strings): not `;`,
  `{` or `}` means the statement goes on, and the line's own indent is kept
  when deeper -- never added, so a line too shallow is still brought in.
  Measured over `examples/` and `ide/` (2026-11-28): Format would rewrite 2374
  lines in 137 files before, 498 in 60 after. What is left is mostly a line
  that closes and opens delimiters at once (`}, (answer) => {`), which the
  stack counts differently from how this tree indents it.
  **Selection or whole file, one undo and one `Change`.** The edits are
  leading-whitespace deletes and inserts, bottom-up, inside one user action;
  the buffer's `changed` signal is muted while they run and one `Change` is
  raised at the end, because a handler that redraws would otherwise pay per
  line. The text is read with hidden characters included, so a folded line is
  formatted rather than skipped -- and the fold opens, as it does for any edit
  inside it. The cursor and selection are mapped by line and by their place in
  the line, so a formatted word keeps the caret on it. `tests/widgets`
  (`Format`) holds all of it.

- **A PDF form is two layers, and neither one can do the other's job.** Cairo
  writes the page and knows nothing about AcroForm; PoDoFo parses that PDF and
  adds the widgets. `PdfDocument.AddFields` is the C surface over a C++17 bridge
  (`bta_pdf_podofo.cpp`); the coordinates are **PDF points with the origin at
  the bottom-left**, which is why `ReportDocument.formFields` turns its
  top-left design over exactly once. A `Signature` is a `/Sig` widget with no
  value: the signer's own application fills it, so Bintana never holds a private
  key. The bridge writes beside the PDF and renames, so a failed field addition
  leaves the file as it was. PoDoFo is optional at build time; without it
  `PdfDocument.CanWrite` is false and `AddFields` says so. (It was `PdfForm`
  until `PdfDocument` became one object for a PDF, read and written.) `tests/report`'s `testForm` holds the one-page measure,
  the rectangles, the AcroForm, the signature field and the text field's value.

- **An offset is a character and an index is a JavaScript number, and the
  runtime has a verb for each so no caller crosses them by hand.**
  `Offset`/`OffsetAt(line, [column])` count **characters**, as `Column` and
  `Select` do -- an emoji is one, and `OffsetAt(Line, Column) === Offset`.
  `LineOf(index)` (and `Text.LineOf(text, index)`) receives the **index a search
  returned** -- the number `Regex.Index`, `indexOf` and `slice` speak, which
  counts UTF-16 units and calls that emoji two. **The conversion is a walk and
  not an identity**: on `"🙂\nx"`, index 2 is the `\n` (line 1) while character
  2 is the `x` (line 2), so handing a search's index straight to GTK's
  `get_iter_at_offset` answers the wrong line on any file with an astral
  character before a break -- silently, and correctly on every file without
  one. That is why `LineOf` reads the text and the other two do not: GTK
  answers a character directly. **The separators are GTK's, since the line goes
  to `GotoLine`**: `\n`, `\r\n` as one, a lone `\r` and U+2029 break; U+2028
  does not break a buffer although Pango breaks it, so `Text.Lines` and
  `LineOf` disagree on that one character. Eight crossings in the IDE became
  `Text.LineOf`; `Live.lineAt` was dead and went; `Live.caret` stays hand-rolled
  on purpose, because it compares against a match's `Index` and both sides are
  already JS numbers.
- **`Editor` is abstract for one reason, and it is not tidiness.** `texts`
  accumulates *down* the class chain (`class_list_of`), and there is no way for a
  child to refuse what its parent declared. A plain `TextEditor` should declare
  its `Text` as prose -- a form may put a starting note in one, and it is a
  caption like any other -- while a `SourceEditor` must never, or a `.po` file
  would rewrite somebody's source, silently and only in one language. Siblings can
  disagree about a property; a child cannot disagree with its parent. If either
  class ever needs the *other's* metadata, the answer is not to reparent them:
  it is another sibling.
- **A renamed control fails silently in a `.form`.** `applyNode` assigns what a
  file declares (`widget[key] = value`) and never asks whether the class has that
  property, so a `.form` that still says `TextEditor` where it means the source
  one loads the plain editor and its `Language`, `ShowLineNumbers` and the rest
  become ordinary JavaScript properties on the object -- no error, no
  highlighting, no gutter. Every `.form` in this tree was converted with the
  rename; a project outside it has to be, and there is nothing that will say so.
- **The two defaults the editors disagree about are `Wrap` and the font**, and
  both are deliberate: prose in a narrow box with a horizontal scrollbar is
  unreadable, and code that wraps hides its own indentation. So `Wrap` starts
  `true` on a `TextEditor` and `false` on a `SourceEditor`, and only the source
  one is monospaced. A test asserting a default has to build a **fresh** control
  for it -- `this.Ed` has been through the source editor's own tests by then, one
  of which turns wrapping on, and that is a failure that only appears in a full
  suite run.
- **`gtk_source_init()` has to be called, and nothing says so when it is not.**
  It registers GtkSourceView's GResources, and every part of the library that is a
  plain widget works without it -- view, buffer, highlighting, undo, search. Only
  what is built from a template fails, and the completion popover is the one thing
  that is: it appears once, is never dismissed, is left behind as a stray window,
  and then `gdk_popup_present: assertion 'width > 0' failed` forever. It reads as
  a bug in the completion provider and it is not one (gtksourceview#300, closed
  on exactly this). **And it goes in `on_activate`, not before
  `g_application_run`**: what it does is load CSS against the default display, so
  called before GTK is up it is a silent no-op --- `gdk_display_get_default()`
  answers `(nil)` there. `gtk_source_finalize()` runs on the way out, or the
  library's static data is what `tests/asan.sh` reports as ours.
- **GtkSourceView 5 draws the mark tooltip itself, and nothing was asking it
  to.** The renderer that owns the mark lane implements `query_tooltip`, and GTK
  calls a widget's `query_tooltip` only when *that* widget carries
  `has-tooltip` -- which GtkSourceView sets on the view alone. So the
  implementation is unreachable and a mark's message never shows, while the
  `Mark(line, kind, [text])` row, `docs/widgets.md` and the C comment beside it
  all promised the tooltip for as long as nobody hovered an icon. Measured on
  5.20.0 with a real pointer on an `Xvfb` of its own: hovering a `Warning` mark
  drew nothing, and `mark_tooltips_on` -- two lines asking every renderer of the
  left gutter for tooltips, called where `ShowMarks` creates the renderer --
  turns the same build into the message in GtkSourceView's own tooltip.
  **That is the whole check, because the effect needs a pointer**: the suite can
  only say the text is on the mark, which it already did, and did.
- **A `Diagnostic` is one anonymous `GtkTextTag` per range, and its sentence is
  the view's own tooltip.** The tag carries `underline` -- `PANGO_UNDERLINE_ERROR`
  for `Error`, a single line for the other two -- and `underline-rgba`, which is
  3.16's property and therefore present at the 4.10 floor. The tooltip needs
  `has-tooltip` on the *view*, the same trap as the mark lane above; the tag has
  no tooltip of its own. The tag is **removed from the table** when the
  diagnostic goes, not merely unapplied: `Live` clears and re-adds every 400 ms,
  and a table that only grew would carry every underline the session ever drew.
  GTK adjusts tag ranges with edits, but a diagnostic is about a token that was
  read from a particular text, so the caller clears and re-adds after an edit
  instead of trusting where the range ended up; `Diagnostics([kind])` is the
  reader that makes the range assertable, as `Marks` does for the gutter -- and
  it reads the tag's toggles, not what was asked, because the two differed.
- **`gtk_text_iter_forward_chars` crosses line breaks**, counting each as a
  character. `Diagnostic` used it for both ends, so a length past the end of
  the line underlined the lines below (`1:9+21` for a 1-character token), a
  column past the end started on another line, and the column a parser gives
  for *unexpected end of input* -- one past the last character,
  `Source.Check` says `2:10` on a 9-character line -- was an empty range,
  dropped: the IDE's commonest syntax error had a gutter mark and no
  underline. `diagnostic_range` keeps it to the named line, with the last
  character for a column at or past the end and the nearest character above
  for an empty line; `Diagnostics()` read back the asked range all along, so
  no test saw any of it.

- **A scroll asked of an editor with no size is dropped, whatever
  `scroll_to_mark` promises.** A `SourceEditor` built, filled and put on a new
  notebook page, then `GotoLine(65)` in the same turn: `ScrollY` stayed 0 for
  good (GTK 4.22); the same call once the view had a rectangle scrolled. The
  IDE's double click on a control opens the `.js` exactly that way, so a new
  handler at the end of a long file opened below the fold. `reveal_mark`
  (`bta_text.c`) asks again on the vertical adjustment's first page size --
  the first allocation, and no cost for a tab never shown, where a tick
  callback would keep the frame clock running -- from an idle that holds the
  view. `tests/widgets`' `EditorReveal` and `tests/ide`'s `handlers` are red
  without it. **It asks once, when there is a size, and not at once as well**
  (2026-12-30): the early request left an animation on the adjustment, and a
  `TextEditor` stayed at the top 33 to 36 times in 40. `Append` had a scroll of its
  own that no size ever followed -- a log filled before it was shown opened at the
  top, 30 of 30 -- and goes through `reveal_mark` now. And **GTK does not always
  say the page size**: with the lines measured before the first allocation the
  adjustment keeps 0 and raises no `changed`; `page_tick` says it
  ([the issue](../issues/UPSTREAM-gtk-textview-page-size.md)).
- **`CanUndo` inside `Change` is the state before the edit.** A typed key is a
  GTK user action, `changed` fires inside it, and the undo history answers
  `can-undo` false while an action is open; it closes the step in
  `gtk_text_buffer_end_user_action` *after* emitting `end-user-action`, so
  not even an `_after` handler there sees it (measured: false inside the
  `Change` of every keystroke, true on the next idle; undo and redo, which are
  no user action, lag the same way). Deferring `Change` to the end of the
  action was tried and is not enough; the description says to read it on the
  next turn, which is what `MainForm.Editor_Change` does for the IDE's Undo
  and Redo. Not covered by `tests/ide`: only a real keystroke shows it, and a
  `Insert` from code is no user action.

- **`gtk_spin_button_new_with_range` starts at the minimum, and a
  `DecimalBox` read that back as its value.** The box notes its own `Decimal`
  (zero at birth) and renders it; GTK's double is only a carrier. But the
  first `output` GTK sends once the field is shown is read as a step from GTK
  (`decimal_read_back`), and the adjustment was still at `-1e15`, so every
  DecimalBox nobody had given a value showed `-1000000000000000,00` a frame
  after it said `0,00` -- in the designer too (`examples/bound`'s balance),
  with no `Change`. `testDecimalBox` asked in the same turn and never saw it;
  `DecimalBoxShown` waits for the field to be laid out. `SpinBox` had the
  `set_value(0)` all along.

- **`Spell` is one library, liblanguage, and one language for words and
  sentences.** It was libspelling for the words, which needs GTK, wants an
  exact dictionary code and knows no sentence; with two libraries a program
  kept two lists of languages. `bta_spell.c` has no toolkit in it, so the
  console host and a `Task` check too; `bta_spell_editor.c` only draws.
- **Two engines, because loading excludes everything else.** `catalogue` never
  loads a language and answers `Available`, `Languages` and `Supports` while
  `engine` is loading one, which with its rules takes 0.3 s for Spanish and 1.7 for German. On
  `engine`, a load, `Add` and `Ignore` take the lock for writing. A `Grammar`
  that is reading a long text is cancelled by a waiting writer and starts
  again, or `Add` in a menu would wait for it. The wait is a loop on `writers`:
  glibc's reader-writer lock prefers readers, so a yield was not enough.
- **The rules wait for the first `Grammar`.** The words of a language are about
  20 MB and a tenth of a second (`ll_engine_load_speller`); with the rules,
  Spanish is 85 MB and English 180. `ll_engine_load_language` adds them to the
  same language, so its speller, `Add` and `Ignore` stay, and a pack whose rules
  are damaged still checks words. None is ever unloaded.
- **The scanner is ours, and the library's speller answers about one word.**
  The library's spelling rule reads whole sentences, a hundred times slower,
  and the underline runs as the person types. What the speller does not know is
  a word made of two (`l'école`, `it's`): it is right when its pieces are, the
  elided one tried with its apostrophe. Scripts that write no space between
  words are not marked at all: there is no telling where one ends.
- **An editor never loads a language in its own turn.** `ready_code` starts a
  job and the scan comes back when it ends. A job has its own copy of the text
  and reaches the tagger through a pointer the tagger clears when it goes; the
  serial of the text tells an answer about an older one, and a menu over a
  sentence does not open when they differ.
- **The person's own words are one file for every language**,
  `liblanguage/personal.dic` under the user's data directory, taken once from
  Enchant's. The suite never calls `Add`: `tests/spell.sh` does, with
  directories of its own.

## Calendar, radios and pickers

- **Re-grouping a check button that is already in the target's group closes the
  chain into a ring.** `gtk_check_button_set_group` moves a button out of its
  list and into the target's, so pointing one at a group it is already in unlinks
  and relinks it inside itself. Nothing complains; the next click walks the group
  to turn the others off and walks forever, and what you see is a test with no
  output and a process that will not end. `bta_radio_regroup` unlinks **every**
  child first and only then rebuilds, which is one pass more and the only shape
  that cannot make a cycle.
- **A radio taken out of a container is still linked into the chain it left.**
  GTK4's group is a linked list, not a name, so `bta_radio_regroup` unlinks the
  child *first* and then rebuilds the slot's chain — otherwise turning that radio
  on later turns something off in a container it is no longer in, which is a bug
  found months later. Every path that adds or removes a child goes through it
  (`bta_container_attach`/`detach`), and it returns at once for anything that is
  not a `CheckButton` -- which is one class now, a tick until it is given a
  `Group` and one of a set afterwards, because GTK4 has no radio widget to
  mirror.
- **`GtkCalendar` has one date and no notion of the month on screen**, so turning
  the page *is* a change of value: two presses of the next-month arrow moved
  `Value` from `2026-03-08` to `2026-05-08`. Until this was found it raised
  nothing -- `day-selected` does not fire on a page turn, only `notify::month` --
  so a form's date silently went stale, and a `DatePicker`'s button label with it
  (it read March while `Value` answered May). `on_date_page` in `bta_controls.c`
  is all three answers together: the marks in view, the label, and `Change`. Both
  it and `on_date_selected` are blocked while `Value` is assigned, or one
  assignment that lands in another month would raise the event on the way and
  again at the end.
- **A `Calendar`'s mark is a date and GTK's is a day of the month.**
  `gtk_calendar_mark_day` takes 1-31 and marks it in whatever month is displayed,
  so marks would follow the page and land on the wrong days. What the widget keeps
  is the list of dates (sorted, normalised, `MARKS_KEY`); GTK's marks are redrawn
  from the part of it in view every time the month changes.
- **The page-turn path has no suite coverage and cannot have any**, because
  nothing in JS can turn the page: `Value` blocks the handler by design and there
  is no way to press GTK's own arrow. It was measured instead, and this is the
  command that does it again -- an `Xvfb` of its own, because `xvfb-run` owns its
  display for one command and this needs two:

  ```sh
  Xvfb :99 -screen 0 1024x768x24 & sleep 2
  DISPLAY=:99 ./build/bintana-gui <probe-project> &            # a Calendar at 8,60
  W=$(DISPLAY=:99 xdotool search --name CalProbe | tail -1)
  DISPLAY=:99 xdotool mousemove --window $W 133 72 click 1     # the > arrow
  DISPLAY=:99 import -window $W /tmp/turned.png
  ```

  The same shape answered "is a mark drawn at all", which JS also cannot see: four
  renders compared with `tests/probe.sh diff` -- a mark in the month on screen
  changes the picture, one a month away changes **zero pixels**, and turning the
  page to that month brings it out.
- A `GtkCalendar` has no whole-date setter below GTK 4.20 (`select_day` is
  deprecated in favour of a `set_date` that raises the floor), so `DatePicker`
  sets year, month and day — day to 1 first, or standing on the 31st and moving to
  February clamps on the way through — with the handler blocked for the three so
  one assignment is one `Change`. **The three setters are 4.14, not "old"**, and
  the floor this tree declares is 4.10: `gtk_calendar_set_day`/`_month`/`_year`
  and `gtk_css_provider_load_from_string` (4.12, the appearance sheet) were the
  only four calls above the floor, and each has a `GTK_CHECK_VERSION` guard now
  falling back to `select_day` and `load_from_data`. CI runs GTK 4.14, so no run
  here could ever have said so; the check is `GDK_AVAILABLE_IN_*` in the header,
  which is the same rule the `GDK_ACTION_NONE` note above states.
  **And a signal is not a call, so that scan did not see it**:
  `GtkSpinButton::activate` is **4.14**, and on 4.10–4.13 the `g_signal_connect`
  was a critical at startup and `SpinBox`'s `Activate` an event that never
  fired -- nothing compiles differently. (It is the inner `GtkText`'s `activate`
  now, on every GTK: the spin's own **stays silent for the Enter that commits a
  value**, by design, so a person had to press it twice. The spin's handler on the
  text runs first, so the value is in place; `SPIN_REFUSED_KEY` says the text was no
  number, and that Enter raises nothing. **GTK reads a word as 0**, with `Numeric` off, or a
  lone `-` with it on: `on_spin_input` keeps the value.) A signal's `version` is in the GIR
  (`/usr/share/gir-1.0/Gtk-4.0.gir`) or the docs, and a property's is too;
  check both, not only the functions.
- **`TextBox.Completion` is `GtkEntryCompletion`, and that is deprecated.** It
  is still the only entry completion GTK4 has -- the deprecation message says
  *use `GListModel`*, but the completion's model is a `GtkTreeModel` and there is
  no replacement constructor. The calls are wrapped in
  `G_GNUC_BEGIN_IGNORE_DEPRECATIONS`, the way `bta_fixed.c` does for its one
  deprecated call, so the build stays silent. The list is replaced whole and
  every entry is checked as text before the model is touched: a refused array
  leaves the words that were there. `[]` offers nothing.
- **`TextBox.Mask` formats on `changed`, and blocks its own handler.** The
  entry's text is filtered into the mask in C and written back with
  `gtk_editable_set_text`, with `changed` blocked across that write so one
  keystroke is one `Change`. The caret goes to the end: a masked field fills in
  order, and a caret kept mid-string while the literals move is the bug the
  `Change`-handler version had. `Text` assigned from code is strict -- it throws
  rather than dropping -- and a new mask that the current text does not fit is
  refused whole, leaving the old mask and text.
- **A `ComboBox` has no empty text and, with items, no empty state.**
  `cmb.Text = ""` throws `'' is not one of <name>'s items`, and `Index = -1`
  **moves nothing**: GTK's autoselect leaves the first row chosen the moment
  `Items` is assigned, and only `Clear()` leaves none. Measured -- `Items` then
  `Index = -1` still reads the first row, and a sample written to show *nothing
  chosen* came up saying *Low*. So a form whose field can be empty gives the
  combo a placeholder row (`Items = ["—", …]`) and selects that when there is
  no record; `Index = -1` is what an *empty* list reads, not a way to empty
  one.
- **That autoselect is an event, and during a `.form` load it arrives before
  the form has the `Cmb` it names.** `notify::selected` is wired straight to
  `Select` (`on_combo_selected`), so both roads the loader takes raise it --
  `Items`, whose one splice leaves the first row chosen, and `Index` -- while
  the window is still being built. The handler runs, `this` is the form under
  construction, and **the control it reaches for is not bound yet**: on
  `examples/flood`, assigning `Items` on `CmbSize` called `CmbSize_Select` →
  `newGame()` → `this.CmbSize.Index`, and the runtime printed
  `TypeError: cannot read property 'Index' of undefined` with the stack naming
  the road -- `at CmbSize_Select`, `at set Items (native)`, `at Form (native)`.
  The window still opened; the handler was the only casualty, which is exactly
  why this is written down. The handler guards on something only `Form_Open`
  can have made (`this.board` there), not on the selection looking meaningful;
  a handler installed with `On` before the `Items` it is for is the same case
  in code.
- **A `DatePicker`'s empty state is a flag of its own, and a `Calendar` refuses
  one.** `Value = ""` is *no date* -- the state GTK's calendar has not got -- so
  an **optional `Field.Date` round-trips through a picker**: the button reads
  `Placeholder` (an em dash by default), picking a day is the one gesture that
  ends the empty state, and browsing months in an empty picker does not fill it
  in. It is the field's and not the month's: a `Calendar` refuses `""` rather
  than accepting it and lying. **The limit it replaced is what put `required`
  into a shape**: `examples/clients` declared `Since` that way because the
  control could not show *no date*, which is exactly the kind of leak a declared
  binding has to decide about -- the field is optional now, and the empty date
  is what a new record shows. `docs/plans/data-plan.md` records the pair of
  widget limits that example found.

## Terminal and the output pane

- **A click in a `ReadOnly` `TextEditor` does move the insertion cursor**, so
  `Line`/`Column` say where it landed and `Selection` is `""` -- which is the
  whole of what replaced VTE's `LinkPattern`. Measured with a real pointer
  (`xdotool` on an `Xvfb` of its own, a two-file probe under the scratch
  directory), because none of it is answerable from the suite: there is no
  synthetic pointer here.
- **...and the handler is `MouseUp`, not `Cursor`.** `Cursor` fires on the click
  and looks like the obvious one -- it also fires on every arrow key, so reading
  a log with the keyboard would open a file per keystroke. Same probe, same
  sitting: a plain click gives `Cursor` (at press), `MouseDown`, then `MouseUp`
  with the cursor already there and no selection; a drag gives `Cursor` events
  with a growing `Selection` and, usually, **no `MouseUp` at all** -- GTK's own
  drag gesture claims the sequence, which is the VTE trap above seen from the
  other side. `Selection !== ""` is still the guard, because "usually" is not a
  contract.
- **`Terminal.Stop()` does not end an interactive shell, and the pty does.**
  Bash ignores SIGTERM when it is interactive, so the IDE's terminal tab still
  reads `Running === true` after `stopShell()` -- which looked like a leak
  waiting to happen. It is not: closing the pty makes the kernel hang up its
  foreground process group, which is what closing a terminal window has always
  meant, and VTE does that when the widget goes. Measured by starting a bash in
  the tab, quitting the IDE and looking for it (`ps`): nothing left behind. So
  the SIGTERM is for everything that *does* honour it, and following it with a
  `Kill()` would be the IDE sending SIGKILL to whatever build or editor somebody
  had running. A test can only assert the first half, so it drives `SHELL` at
  `/bin/cat`; the second half is a by-hand measurement and says so.
- **On Windows the terminal is ConPTY plus libvterm, and three of its details
  are not optional.**
  1. **`CREATE_SUSPENDED` disconnects the child.** ConPTY connects a process
     while starting it; a suspended process is never connected, its stdout falls
     back to the parent's handle and the pipe carries only conhost's opening
     sequences. Measured: `cmd /c echo HELLO` appeared in the parent's redirected
     output, not in the terminal, until the flag was removed.
  2. **`STARTF_USESTDHANDLES` with the three handles zeroed.** Without it
     `cmd.exe` inherits the parent's stdout and its own `echo` bypasses the
     pseudoconsole. Windows Terminal's `ConptyConnection` sets exactly that.
  3. **Keys travel as win32-input-mode (`CSI Vk;Sc;Uc;Kd;Cs;Rc_`).** ConPTY
     announces it with `CSI ? 9001 h`. Writing the byte `0x03` is not a Ctrl+C
     key event there: `ping -t` keeps running, while the same sequence for
     `VK_CANCEL` is delivered as a `CTRL_BREAK_EVENT` to a child that installs a
     handler. The terminal scans the announcement in the output before libvterm
     sees it and encodes every key in that form; plain VT remains the fallback.
- **Closing ConPTY while the output pipe is undrained deadlocks.** The reader
  thread must keep reading and discarding even after `closing` is set, because
  `ClosePseudoConsole` waits for conhost and conhost can be blocked writing its
  final frame. The shutdown path terminates the job first, cancels the reader's
  synchronous read, and waits for both threads before closing the handles.
- **The terminal's IM context belongs to the area only while the area is
  realized.** GTK's Windows IME context (4.24.1, read in `gtkimcontextime.c`)
  adds a display message filter in `focus_in`, with itself as data, and removes
  it only in `focus_out`, which returns early once the client widget has no
  surface. Neither its dispose nor `GtkIMMulticontext`'s teardown calls
  `focus_out`. The multicontext also keeps a `notify::gtk-im-module` handler on
  the client's settings until it is told the client is gone. The terminal
  set its client once at build time and never cleared it, so a terminal deleted
  while focused left a filter pointing at a freed context:
  `gtk_im_context_ime_message_filter: assertion 'GTK_IS_IM_CONTEXT_IME (data)'
  failed`, then an access violation. The client is now set on `realize` and
  taken away on `unrealize`, after a `focus_out`, as `GtkText` does. Any C that
  owns a `GtkIMContext` does the same.
- **The job object is what leaves no grandchildren behind.** A `KILL_ON_JOB_CLOSE`
  job per terminal plus `ClosePseudoConsole` is the Windows spelling of the pty
  hangup; `Kill()` terminates the job, and a runtime that exits does too.
- **`Exit` waits for the reader, so do not wait for the reader.** ConPTY does not
  close the output pipe when the child exits -- only when the pseudoconsole
  closes -- so a waiter that joins the reader delays `Exit` by its whole timeout.
  The waiter waits 50 ms, drains what is queued, and raises the event; the final
  bytes are still in the queue and are drained first.

**A key an editor would take is not `KeyPress`'s, and the call that proves it
is the one a test cannot make.** `KeyPress` is a *bubbling* controller on
`w->gtk` -- right for a form's shortcuts, "whatever has the focus gets first
refusal" -- so on a `SourceEditor` the view has taken Tab, Enter, the arrows and
every printable key before it is raised: a real `a` typed into one never reached
`Editor_KeyPress` at all (measured with `xdotool` on a bare `Xvfb`, no window
manager: the focus follows the pointer). Calling `Editor_KeyPress("Tab", ...)`
from a test reached the handler either way, which is how the first version of
the snippets' Tab passed its tests and did nothing in a window. **`KeyPreview`**
(`bta_text.c`, `on_key_preview`) is the same key on a `GTK_PHASE_CAPTURE`
controller on the *view*: the controllers of one widget run in the order they
were added, capture ones first, and the completion's own is added when it is
first asked for, so this one is before it and a Tab with the popup open still
reaches the handler. `tests/widgets`' `EditorKeyPreview` runs a child under
`xdotool` and is red with the phase changed back to bubble. **A new event for a
key a control's own widget handles wants the capture phase and a test that sends
a real key.**

**An input method in front of a key controller eats the key.**
`DrawingArea.InputMethod` hands the widget's own key controller (the one
`KeyPress` is raised from, published as `bta_widget_keys`) a
`GtkIMMulticontext` with `gtk_event_controller_key_set_im_context`. GTK then
filters every press through it **before** `key-pressed`, and a press it turns
into text never becomes one: with the input method on, `a`, Space and a dead
acute followed by `e` arrived as `TextInput("a")`, `TextInput(" ")` and one
`TextInput("é")`, while Ctrl+B, BackSpace, the arrows and Return stayed keys
(measured with `xdotool` on a bare `Xvfb`, the simple context: GTK's fallback
when no `GTK_IM_MODULE` is running). The controller does not move the context's
focus, so the property adds a focus controller of its own that calls
`focus_in`/`focus_out` (and `reset` on leaving, so a dead key pressed in the
drawing does not accent the next letter typed elsewhere). The property is off by
default for exactly this reason: a canvas that reads letters from `KeyPress` goes
quiet when it is turned on. `tests/widgets`' `DrawingInputMethod` types both ways
in a child and is red with the `set_im_context` line taken out.

**An editor with a minimap is a box, and four helpers learned it.** A
`GtkSourceMap` sits beside the scroller, so a `SourceEditor`'s `w->gtk` is a
`GtkBox` holding the `GtkScrolledWindow` (and the map, built the first time
`ShowMap` is turned on -- a hidden map still follows the buffer, so an editor
that never shows one must not own one). Everything that took `w->gtk` for the
scrolled window -- `bta_scroll_watch`, the adjustments `ScrollX`/`ScrollY` read
and `on_scroller_moved` -- goes through `bta_scrolled(w)`, which finds it by the
`"bta-scrolled"` datum on the box. A new reader of an editor's scroll position
is `bta_scrolled`'s, never `GTK_SCROLLED_WINDOW(w->gtk)`. `tests/widgets`'
`EditorMap` asserts the map by what it does to the room (a wrapped text gets
taller beside it) and that the scroll survived the box.

**Folding is lines made invisible, and four things about GTK shaped it.**
GtkSourceView has no folding, so `SourceEditor` builds it from a
`GtkTextTag` with `invisible` per fold (two marks hold the range), a
`GtkSourceGutterRenderer` subclass for the `▾`/`▸` markers, and
`FoldRanges` from the program -- only whoever knows the language knows where a
block ends. *(1)* **GTK does not join two lines because the break between them
is invisible.** Each buffer line stays a paragraph; a line whose text and break
are both hidden has no height, and a line with only its break visible is an
empty row. The first version hid "from the end of the start line to the end of
the last" and left one blank row under every fold (cursor Y of lines 1..4 came
out `0,18,18,36`); a fold hides `Start + 1` to `End` **whole, breaks included**
(`from` = the start of the first hidden line, `to` = the start of the line
after, or the end of the text). *(2)* **`gtk_text_buffer_get_text(..., FALSE)`
leaves hidden text out**, so `Text` on a folded buffer was the file minus the
fold and saving it would have deleted code: `Text`, `Selection` and `LineOf`
ask for hidden text too, and `tests/widgets`' `EditorFold` is red with the
getter put back. *(3)* **`GtkSourceSearchContext` does not look in invisible
text** -- one match before a fold, none after -- so `Search` and `FindNext`
open every fold first: *nothing found* about code that is in the file is a wrong
answer given in silence. *(4)* **The line-number renderer draws a hidden line**,
at the height it has, which is none, so three numbers print over each other.
GtkSourceView offers no way to skip a line, so the first time anything is folded
the view's numbers are switched off and a renderer of ours (the same class as
the markers, `numbers` set) takes their place at the same position; `ShowLineNumbers` asks
whichever is in use. A renderer that overrides `begin` must **chain to the
parent's**, which is what creates the Pango layout the text is drawn on: without
it every line printed `Pango-CRITICAL: assertion 'PANGO_IS_LAYOUT'` and the
margin was empty. An edit that lands in a fold opens it (a typed character
inside invisible text cannot be seen), but one at the end of the line the fold
hangs from is an ordinary edit; `to` has *left* gravity so the range does not
grow over text inserted at its edge, and the one case offsets cannot decide --
text inserted exactly there -- asks whether it took the fold's tag.
`bta_editor_reveal` opens what hides a line, for `GotoLine` and `Select`. **A closed fold leaves dots after its line, because a margin marker alone does not say that code is there** (the report:
"beyond the icon it is not clear there is folded code"; Android Studio joins the brackets and shows an ellipsis between them).
GtkTextTag has no replacement text, and a `GtkTextChildAnchor` is a character in the buffer, which would change `Text`, so the dots are a `GtkLabel` added with `gtk_text_view_add_overlay`, whose coordinates are the buffer's and which therefore scrolls with the text. It sits after the last character of the line the fold hangs from (`gtk_text_view_get_iter_location` of the break), and nothing signals that layout moved a line -- a resize, a wrap, a font -- so a tick callback on the view puts each chip where it belongs, moving it only when the place changed, and hides one whose line is itself inside another fold (it would be drawn over the outer one's row). The text after the dots is the range's `Tail`, supplied by the program because only it knows what is at the other end; the chip is the `bta-fold-chip` class of `runtime/css/base.css`. The IDE's ranges end on the closer's line, so the closer is hidden with the rest and the chip says it. **An overlay cannot be taken out again:** `gtk_text_view_remove` on one answers `GtkLabel is not a child of GtkSourceView` and the label stays, so after the first click opened a fold its dots were still there, still clickable, with a mark that had been deleted -- the second click went through a dangling pointer (reported from the IDE as *it breaks on the second click*). A chip is therefore never removed: opening a fold hides it and puts it in a spare list, the next fold takes it back, and the view disposes of the rest when it goes. `EditorFoldClick` drives all three stages with a real pointer -- the marker closes, the dots open, and clicks on where the dots were change nothing -- and is red with the hide taken out. The chip's presence is verified by a screenshot -- there is no tree to ask for an overlay. The
click is verified with `xdotool` (`EditorFoldClick`), and a screenshot (a look:
it is the only way to see the gutter) is how the stacked numbers were found.

**Accessibility is applied where the focus is, and four things about GTK shaped
it** (R2 of the audit). `AccessibleName`/`AccessibleDescription` are
`gtk_accessible_update_property` and `Label.For` is `..._update_relation`, but a
screen reader reads the widget that has the *focus*, which is often inside the
outer one -- the `GtkText` in a `GtkEntry`, the toggle in a `GtkDropDown` -- so
`bta_a11y_walk` applies each to the control and to the focusable widgets up to
three levels down (a `TableView`'s cells are widgets too; not ten thousand of
them). *(1)* **`gtk_widget_get_tooltip_text` returns `const char *`**: GTK lends
it. The first version freed it, and `get_tooltip_text` answered the same dangling
address on the next call -- `free(): double free detected in tcache`, and a name
that came back as garbage first (`s=[$\xef]`). The rule in `AGENTS.md` about the
transfer annotation of every `get` was exactly this, and was read after.
*(2)* **A reference list in the variable arguments is the accessibles and a
`NULL`**, `update_relation(a, LABELLED_BY, label, NULL, -1)`, not a `GList`: a
list is taken for one object and answers `Reference of type (null) does not
implement GtkAccessible`. *(3)* **GTK has no reader for a property's value**, but
`gtk_test_accessible_check_property` returns NULL when the value is the one given
and **the value it has** when not, so asking with one nothing has reads it --
measured, with a plain probe, against the default backend and `GTK_A11Y=test`;
with `GTK_A11Y=none` there is no context and it asserts, so `AccessibleInfo()`
asks `gtk_accessible_get_at_context` first and answers nothing. That is what
makes the tests assert what a screen reader is *told* rather than that a property
was assigned (the derived names have no assignment). *(4)* **A button is always
`LabelledBy`**: GTK labels it by its own words, so only a field's answer says
anything about a caption. An icon-only button is named by its `Tooltip` up to 60
characters (`A11Y_TOOLTIP_MAX`): `bta_a11y_refresh` runs from the tooltip's
setter, the name's and `button_rebuild`, since words given later must take the
name back from a tooltip. A `.form` applies properties before the siblings
exist, so `Label.For` given a name not yet built is kept and settled by
`bta_labels_resolve` at the end of `form_build`; `tests/widgets`' `Fielded`
component declares the caption first on purpose, and is red with the resolve
taken out. **`Captioned` is a class of `forms.js`'s own** -- the first fixture
was called that and the project stopped with *redeclaration*.

**`AccessibleHidden` is GTK's own state, which GTK rewrites.** `HIDDEN` is *true*
while a widget is not mapped and *false* once it is, written by GTK **after** the
`map` signal has been emitted -- measured in a plain probe: a `connect_after`
handler set `true` and saw `false` written over it. A decorative mark therefore
survived `Visible = false; Visible = true` only after being put back **in an
idle** that holds a `GWeakRef` and nothing of ours, so a control deleted in the
meantime is simply gone. `notify::visible` happens to run after GTK's write but
is not emitted when the *parent* hides the child (leaving a page), which is the
case that matters, so it is not the hook. `has_state(HIDDEN)` is true for a widget
that is on screen too, with the value false: `AccessibleInfo().Hidden` asks for
the value (`check_state(..., FALSE)` answers non-NULL when it is not false), and
is true for a control not yet shown, which is the truth. Reading it right after
`Add` therefore says `true`: the test waits for a frame, and counts the wait
(`waiting++`), or the assertions after it are a smaller total and not a red line.
**The idle is `G_PRIORITY_HIGH`, not the default idle's 200.** Any idle is late
enough -- GTK's write happens before the signal returns -- but a default one
waits behind every redraw and timer: in the full `tests/widgets` run the mark
came back **223-294 ms** after the map (eleven 10 ms polls), so a screen reader
read the logo for a quarter of a second, and a test that waited a fixed 60 ms
failed only in the full run. At high priority it is back by the first poll
(47 ms of a busy loop, two asks), and the test waits with `until`.

**Three more things the audit after it found.** *(5)* **`gtk_accessible_get_at_context`
returns a reference** (`transfer full` since 4.10, where it became public): used
as a bare truth test it leaked one `GtkATContext` per widget visited on every
`AccessibleInfo()` -- `a11y_has_context` drops it. *(6)* **The walk stops at
another control**: `bta_a11y_walk` went into a container's children, so a
`Panel` named "Domicilio" named the button inside it "Domicilio", and a
`Tooltip` put on the panel afterwards reset the button's own name to nothing
(`testAccessible` is red with the old walk). A widget tagged with a different
`BtaWidget` is skipped with what is under it; a control's slot carries its own
tag and is still reached. *(7)* **A reset takes away only what the runtime set**
(`bta-a11y-label-ours`, `bta-a11y-desc-ours`), so a tooltip with no name to give
cannot erase a label GTK put on a widget of its own control. A probe against
GTK 4.22 found none to erase -- the spin button's two buttons, the password and
search entries, the drop-down, colour, font and menu buttons and the calendar
carry no `LABEL` property on any focusable child -- so this is cheap insurance
against an older or a later GTK, not a measured fix.

## What a handler takes away, and a limit past the other (2026-12-23)

- **`Activate(index)` selects, and the `Select` in between is the program's**: a
  list emptied there has no row to raise `row-activated` for, and it was raised
  with the freed one. `bta_list_box_choose` holds the row and asks whether it is
  still in the list.
- **A `ComboBox`'s keys go before its model**, in every door: `Select` is raised
  by the model and reads `Key`. And resizing an array of keys keeps the old ones
  on the new rows: empty it first.
- **`SpinBox` and `Slider` take the other limit along.** GTK refuses an inverted
  range with a critical and keeps the old one, so `Min = 2000000` under the
  factory `Max` was not heard. Not a refusal: the two are assigned one at a
  time, and `Max` comes first in a `.form`. **Only the spin brings its value inside
  a new range**: a `GtkAdjustment` leaves it where it was, so `Slider` clamps by
  hand. GTK also keeps the old limit for an infinite one, and takes a step of zero
  or less; both are refused by `range_number_ok` (`RangeLimits`, 2026-12-28).
- **A `Slider` rounds to `Decimals` or to what `Step` needs, whichever is more.**
  With `Decimals` alone, 0 to 1 by 0.05 read 0 where the `.form` said 0.25. GTK
  resets the range's `round-digits` when `digits` or `draw-value` change, so
  every setter of either ends in `slider_round`.
- **`gtk_window_close` does nothing to a window that is not realized**, so
  `Close()` in `Form_Open` was lost. `form_show` realizes it, closes it and does
  not present it, unless `Form_Close` refused.

## Filling a list and a tree (2026-12-23)

- **`TreeView.Add` in a loop is no longer a change per node** (`tree_land`). A
  root waits, what hangs from it goes into a store nothing looks at, and all of
  it lands in one splice: on the first question about rows, or in an idle ahead
  of the frame. A tree filled a second time with one branch of 8000 took 37 s and
  takes 21 ms. **A new function that reads rows must go through
  `tree_selection` or `tree_model`**, which land them; one that touches
  `tree_roots` directly calls `tree_land` first. Adding to a branch already on
  screen is still a change each: 4000 nodes, 380 ms.
- **`SetText`, `SetIcon` and `SetTooltip` say it on the node**, as a table's rows
  do, and not to the store, which opened nodes the reader had closed.
- **Measure a fill the second time.** The first one is quick in GTK 4.22 and says
  nothing; the slow one is a list cleared and filled again.
- **`listbox_count` was a walk, and `Add` asked it for each row**: 20 000 rows took
  18.7 s and take 0.27. The last row knows its index.
