# UPSTREAM: a playbin stopped before it has started freezes or aborts the program

## What the application needed

`Play` and, a moment later, `Stop` -- or another `Uri`, or the `Video` deleted.
Somebody clicking through a list of clips does it with every click.

## What happens

GStreamer 1.28.8 with gst-plugins-rs' `gtk4paintablesink` 0.15.2, on Linux. Two
defects, met by the same gesture, and a third beside them:

1. **A freeze.** `Stop` while the clip is starting and the main thread has not
   been back to its loop since: every run, with 20 to 200 ms of work between the
   two calls. `gst_element_set_state(playbin, NULL)` waits for the playsink's
   lock. The streaming thread holding it is in `gst_play_sink_do_reconfigure`,
   taking the sink out of NULL, and the sink waits for the main thread to make
   its GL context.
2. **An abort.** `Play` again on a playbin that was stopped 4 to 30 ms after its
   first `Play`: three runs in four. The playsink kept the pads of the branch it
   was placing:

       Padname sink_0 is not unique in element streamsynchronizer0, not adding
       gst_play_sink_do_reconfigure: assertion failed: (it)

3. **With no sound server**, opening one can hang inside `libpipewire`
   (`snd_pcm_pipewire_free` joining a loop that does not end), on the same
   streaming thread and under the same lock. About one run in twenty of six
   starts each, on a private bus with no PipeWire, with an `AudioPlayer` as well
   as a `Video`. A desktop session has the server.

## What the runtime does

In `runtime/src/bta_media.c`:

- `engine_prime` takes the video sink to READY on the main thread before the
  pipeline starts, so there is nothing left for it to ask.
- `engine_park` drops a pipeline that had not settled when it was stopped, and
  the next `Play` builds another.

150 runs of six starts each, over `Stop`, `Uri`, `Pause`, deleting the control and
`AudioPlayer`, with a null sound device: none failed. Nothing is done about the
third: `Stop` cannot return before a library that does not.

**Rejected: closing the old pipeline on a thread of its own.** The main thread
never waits, which answers all three, but the old one closes while the next opens
the same video driver, and Intel's VA driver crashed in `vaInitialize`.

## When it goes

The first, when the sink no longer waits for the main thread in a state change;
the second, when a playsink taken to NULL forgets the branch it was placing.
`testMediaStoppedEarly` without the two functions is the check.
