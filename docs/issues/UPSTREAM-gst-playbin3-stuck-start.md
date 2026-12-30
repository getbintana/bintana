# UPSTREAM: on one processor, a playbin3 started after another one can stay there

## What the application needed

A list of clips somebody clicks through: each click stops a clip that is still
starting and plays another.

## What happens

GStreamer 1.28.8, on Linux, with the process on **one** processor. The new
pipeline goes to PLAYING, answers `ASYNC` and stays: `playsink` READY on its way
to PAUSED, `uridecodebin3` and `decodebin3` PAUSED, and no decoder inside. No
error and no message. The program sees `Playing` true, `Position` 0 and no
picture. It is a *fresh* playbin each time, the stopped one having been taken to
NULL, waited for and let go.

It is not the runtime's: a C program with nothing but `playbin3`, two fakesinks,
`set_state(PLAYING)`, N ms, `set_state(NULL)`, `unref`, and the same clip again
in a new one:

| | stuck |
|---|---|
| one processor, stopped at 4 ms | 17 of 30 |
| one processor, stopped at 12 ms | 12 of 30 |
| one processor, stopped at 25 ms | 0 of 30 |
| every processor, stopped at 12 ms | 0 of 30 |
| one processor, never stopped before | 0 of 40 |

100 and 400 ms between the two do not avoid it (10 and 9 of 24).

**In an application the first need not be cut short**: an `AudioPlayer` whose cue
had played to its end, and another made after it, stuck the same way once in four
on one processor. The C program does not show that one (0 of 40). It is what
`testMedia` ("a cue answers") and `testMediaAttach` fail with there, now and then;
with four processors neither has.

The older `playbin` does not do it: 0 of 30 stopped at 4 ms and 0 of 30 at 12, in
the same program on one processor. The runtime asks for `playbin3` first and
falls back to it; turning that round has not been weighed.

## What the runtime does

Nothing. Another `Stop` and `Play` gets it going about half the time, which is
the person's own next click; doing it for them would need a clock that tells a
stuck clip from a slow network. `testMediaStoppedEarly` asks again every second
and a half, since what it is about is the freeze and the abort of
[the other defect](UPSTREAM-gst-playsink-stopped-early.md).

## When it goes

When the table above is all zeros.
