# ISSUE: a Flow inside an Expander has no height for the width it is given

## What the application needed

The Math Papper sidebar's Math tab is a palette of folding groups: an
`Expander` per group, and a `Flow` of buttons inside each one.  A group has to
be as tall as the rows its buttons wrapped into at the sidebar's width, and it
has to reflow when the divider moves: the same group is four buttons wide in a
narrow sidebar and seven in a wide one.

## What I wrote instead

After the window is laid out, `measurePalette()` reads
`flow.Bounds().Height` and sets `section.Height = flow.Bounds().Height + 24`,
where `24` is the room the caption happens to take.  The first pass has no
height at all and the sections draw over one another until the second one; a
folded section has to be put back to `0`; and the height the `Flow` reports is
its minimum, not the content's, so the section can leave a gap below the last
row.  The palette works, but the number `24` and the measure-after-layout pass
are guesses around the missing height, and they have to be repeated for every
group and every folding change.

## The code I wish I could have written

```js
const section = new Expander();
section.Text = "Calculator";
const flow = new Flow();
flow.ColumnSpacing = 2;
flow.RowSpacing = 2;
flow.Homogeneous = true;
section.Add(flow);
// The Expander takes the height the Flow wrapped into at the width it was
// given.  No height to copy, no second pass and no caption constant.
```

In a `.form` it is the same statement: an `Expander` whose child is a `Flow`
sizes itself.

## Why the existing words do not cover it

An `Expander`'s slot is a Fixed container, and a Fixed presses its children by
their `Width` and `Height` requests.  A `Flow`'s height is a function of its
width: asking it for a height with no width is asking for the height of a shape
that does not exist yet.  `Allocated` says when a control first has a rectangle,
not what its height is after the width changes, and `Bounds().Height` is the
allocation it was given, which is the wrong number while it is the thing being
computed.  A `Scroller` around the `Flow` was the old workaround, but it brings
a scroll of its own and the one Scroll belongs to the whole page, not one per
group.

## Prior art

GTK4's `GtkWidget` measure has a height-for-width pass, and `GtkBox`, `GtkGrid`
and `GtkFlowBox` use it; a `GtkFixed` does not ask for it.  Qt has
`QWidget::heightForWidth` and layouts that honour it.  .NET's
`FlowLayoutPanel` and `TableLayoutPanel` size a wrapping child by its preferred
size for the width.  Delphi's `AutoSize` does the same for an aligned child.

## How much it mattered

It works, but a part of it is noticeably worse: the palette needs a measurement
pass, a caption constant and a re-measure on every fold and divider move, and it
still leaves space below the rows because the height report is a minimum.
