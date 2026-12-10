# ISSUE: a Split does not report its divider moving

## What the application needed

The Math Papper sidebar's divider can be dragged.  As it moves, the palette's
`Flow` has to wrap into fewer or more columns, and the width it was left at has
to be remembered so showing the sidebar again puts it back.  The application
needs the new position while the divider is being dragged, or at the moment it
is let go.

## What I wrote instead

A `Timer.Every(200, ...)` in `PaperForm` reads `Workspace.Position` every fifth
of a second and calls `fitPalette(width)` when it changed.  The timer runs when
nothing is moving, it changes the palette up to 200 ms after the divider has
already moved, and the application still has to read the width again when the
window closes to remember it.  The `Split`'s own `MouseUp` is no help: the paned
handle is a child of the control and takes the drag, so the control's handler
never sees the button come up.

## The code I wish I could have written

```js
Workspace.On("Moved", (position) => this.fitPalette(position));
```

or the same event declared on the `Split` in a `.form`, carrying the new
`Position` while the handle is dragged.  A drag that ends is not a special case:
the last `Moved` is the one the palette keeps.

## Why the existing words do not cover it

`Split` publishes `Position` as a readable and writable property, and it has
`MouseDown`/`MouseUp` events; neither tells a handler that the divider moved.
GTK's own `GtkPaned` announces `notify::position`, and that is the number the
property reads back, but the runtime does not raise an event from it.  The
window's `Form_Resize` does not help: the window is not resized, the halves in
it are.  Reading `Position` on a timer is the only way left.

## Prior art

GTK4's `GtkPaned` has the `position` property and `notify::position`.  Qt's
`QSplitter` emits `splitterMoved` while the handle is dragged.  .NET's
`SplitContainer` emits `SplitterMoved`.  Delphi's `TSplitter` has `OnMoved`.
Java's `JSplitPane` reports a `dividerLocation` property change.

## How much it mattered

It works, but a part of it is noticeably worse: a timer that is never still, a
palette that follows the divider late, and a width the application has to read
again at close because the drag has no event that says it is over.
