# Probe: what a file is, and why it is not a verb on `File`

`Probe.Image(path) -> { Width, Height }` reads a picture's header with **no
widget and no display**, which is the whole of it. The prior art agrees on the
name and on the operation, and that is why it is `Probe`:
- **`ffprobe`, `exiftool`, ImageMagick's `identify`** -- a probe reads the header
  and says what the thing is without decoding it;
- **Gambas's `ImageStat`** (`gb.image`) -- "returns information about a specific
  image", *not creatable*, used as a static, with `Width`, `Height`, `Depth`,
  `Type`, `Path`. The language closest to this one puts it on an object, not on
  a file verb;
- **Go's `image.DecodeConfig`** and **Qt's `QImageReader::size`** -- both read
  headers only, both on the image side of the library;
- **.NET has nothing**, and that is the evidence: `System.Drawing.Image.FromFile`
  decodes the whole picture, and "the size without loading it" is a Stack Overflow
  question whose accepted answer is a hand-written JPEG parser or a third-party
  package. Where .NET *has* an image object, the size is on it.

**`File.ImageSize` was written first and is the wrong name**, and the argument
against it is the one worth keeping: `File` is for working *on* a file (`Load`,
`Save`, `Info`, `Hash`, `Watch`), and adding a question about a *picture* to the
object that moves bytes around is a category error. It would also be a second
answer for a word: **`File.Info` already answers `Type`**, as a MIME type, so a
`File.ImageSize` puts two answers for one name in one namespace, which is how
`AddNode` came to be documented under `Container` and had to be renamed to `Add`.
`Info` was the other candidate and is refused for that reason; `Meta` is the
standard term for a media file's descriptive data but in a runtime that has
`Record` and `Field` a bare `Meta` already means *the data of a row*.

**The namespace is the design.** `Probe.Image`, and a verb per *kind* of thing
when something needs one -- `Probe.Audio`, `Probe.Video`, `Probe.Font` -- with
deliberately **no `Probe.File`**, because a file's size and time are already
`File.Info`'s and asking twice is how two answers for one word happen. There is
no image *object* in this runtime: `Image` and `Picture` are both controls, and a
decoded picture lives as a `GdkTexture` in the widget's qdata with nothing handing
it out. `Probe.Image` is the measurement without that object, and an object is a
separate piece of work (a new `.c`, five registrations, `gc_mark` and a
finaliser) whose payoff is the decode cache rather than the size.

**It reads the same set of files a `Picture` draws**, because
`gdk_pixbuf_get_file_info` is the header reader and
`gdk_texture_new_from_filename` -- what `Picture.File` decodes with -- is built
on the same loaders. **Which files those are is the machine's answer and not
this runtime's**, and it was first written down wrong: "an `.svg` is `null`
here", stated in the source, here and in `api.json`, and measured false the
first time an application used it -- on Fedora 44 GdkPixbuf reads through
glycin, which has an SVG loader, so `Probe.Image` and `Picture` both answer an
SVG's declared size (`300x100` for `viewBox="0 0 300 100"`). Where no loader
reads SVG, both answer nothing. The property that holds is the agreement, not
the list. **`null` for both "not a picture" and
"not there"**, one answer for one question and the same one `File.Info` gives; a
path that is not text is still a **refusal** through `bta_file_path`, because
`Probe.Image(undefined)` must not quietly probe a file called `./undefined`.

It is `runtime/src/bta_probe.c` and not part of `bta_paint.c` or `bta_sys.c`
because it will grow into file statistics and audio metadata, which have nothing
to do with drawing -- and `bta_sys.c` is already 4 483 lines carrying a different
promise ("verbs that work *on* files", which is the objection above). **A worker
installs it too**, since it is a header read and a dictionary: a report sizing a
logo on a thread is the caller a widget could not have served anyway. A new global
is five places -- the `.c`, its `CMakeLists.txt` line, its init in `bta.h`, and
the two `install` roads, `bta_runtime.c` **and** `bta_task.c`.

## `Probe.Media`: one verb for audio and video (2026-11-29)

The namespace was to grow by kind -- `Probe.Audio`, `Probe.Video` -- and the
first media verb is **one** `Probe.Media`, because audio and video are not
kinds of *file*: a WebM is both, an MP4 may be either, and `ffprobe` answers a
file with its streams rather than a probe per stream type. So the answer is
`{ Duration, Seekable, Bitrate, Container, Title, Artist, Album, Audio,
Video, Tags }`, with one row per stream in `Audio` and `Video`.

**It lives in the media part, not in `bta_probe.c`.** GStreamer is linked by
the parts alone (`docs/architecture.md`, *Runtime parts*), so the verb is
`bta_media.c`'s, added to the `Probe` object the host already has -- or made
first, with `bta_probe_init` adding to it, since the graphical host installs
the parts before `Probe`. In the core `Probe` is the check's stand-in and its
`Media` a lazy name: the first `Probe.Media` opens the part. Without the part
it **throws** saying so: `null` already means "not a media file", and a probe
that answered it for every file on a machine without GStreamer would be lying.

What was measured on the way (`bta_media.c`, *Probe.Media*, has the code):
- **GstDiscoverer was not used**: it is `gstreamer-pbutils`, and the media
  file builds against `gstreamer-1.0` alone. `filesrc ! parsebin` and a
  `queue ! fakesink` per stream, to PAUSED, gives the same facts: the parsed
  caps carry the codec, channels, rate and picture size; tags come on the bus.
- **A `fakesink` per stream with no `queue` never prerolls a file with two
  streams**: the demuxer's one thread blocks in the first sink's preroll and
  the second never gets a buffer. A WebM with sound and picture timed out at
  10 s every time; one stream never did.
- **A `typefind` before `parsebin` answers nothing**: `parsebin` pulls through
  it to its own, and a pulled-through typefind is a proxy -- no `have-type`,
  empty `caps`, for every file. The container is read off `parsebin`'s own
  `typefind` after the preroll, and named by a table (`Ogg`, `MP4`, `WebM`...).
- **GStreamer's `container-format` and `*-codec` tags are translated**: an MP3
  answered "Etiqueta ID3" on a Spanish desktop. They are left out of `Tags`;
  `Container` and `Codec` are this runtime's names.
- **A stream's tags are not the file's**: a WebM's sound track is named
  "Audio", and merged with the file's tags it became every video's `Title`.
  Tags are kept by scope, and a stream's count as the file's only when it is
  the only stream (an Ogg Vorbis, a FLAC keep their title there).
- **The caps on `pad-added` are not negotiated yet** (an MP3's said
  `layer=[1,3]`, no channels): the pads are kept and their caps read after the
  preroll. An MP3 with no Xing header has no duration then either -- the
  parser estimates after many frames -- so its size over its bitrate is the
  length, as `ffprobe` estimates it (30.26 s against ffprobe's 30.22).

Eleven files -- FLAC, MP3, Ogg Vorbis and Opus, M4A, WAV, two WebMs, two
non-media -- probe in 72 ms together in the core.

**The cover is `Cover`, as `Bytes`** (and `CoverType`), out of the `image` tag:
the sample marked front cover when the file marks one -- its `image-type` read
as a plain enum, since `GstTagImageType` is the tag library this file does not
link -- else the first, else the `preview-image`. An ID3 picture is a tag of the
whole file and a FLAC picture block a tag of its one stream, and both arrive
(`tests/media/cover.mp3` and `.flac`). It is the file's bytes untouched, which
`Bitmap.FromBytes` decodes, so a `Picture` shows it with one line.

**`Transcode.Start` reads its input with `Probe.Media` first**, so a file that
is not media or has no sound is thrown at `Start`, before an output exists --
it used to be found by the graph, after `filesink` had created the file, and
arrive at `OnError`. The answer stays on the job as `Input`.
