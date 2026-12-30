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
`testMedia` ("a cue answers") and `testMediaAttach` failed with there, now and then;
with four processors neither had.

The older `playbin` does not do it: 0 of 150.

**The cause is an order.** uridecodebin3 on its way to PAUSED takes its
urisourcebin there and *then* its decodebin3. Between the two the source's threads
may already be pushing: the pads of a decodebin3 in READY are not active, the push
answers `FLUSHING`, and the demuxer and its queues pause for good, as they would
for a pipeline that is being stopped. The log of a stuck start has the demuxer's
task pausing some 15 us before decodebin3 begins its own change. With one processor
the thread just made takes the turn of the one that made it.

## What the runtime does

`engine_prime_decoder` in `runtime/src/bta_media.c`: before a pipeline starts it
takes it to READY and its decodebin3 to PAUSED. The same C program with those two
steps, on one processor, over a Theora, an H.264 and a WebM clip stopped at 4 and
12 ms: 88 of 150 stuck without, 0 of 150 with. Twenty-nine sources (files, HTTP,
redirects, HLS, DASH, subtitles, errors) answer the same with it and without.

**Rejected: the older `playbin`.** It gets no new features, and it loses two things
playbin3 has: HLS and DASH need the demuxers of gst-plugins-bad (with only the
`good` ones it does not open them), and a camera one of whose tracks sends nothing
does not start at all, where playbin3 plays the other.

## When it goes

When the table above is all zeros without it. `testMediaStoppedEarly` on one
processor (`taskset -c 0`) goes red about one run in four without the function.
