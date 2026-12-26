# Zip: a reader of our own, and what real documents said

**Planned with `Random`, `Hmac` and `Gzip` ([`crypto-gzip.md`](crypto-gzip.md), which also lists what
waits for a caller); the reader came first and the writer, `Zip.Create`, after it.** The writer's caller is
`examples/clients` exporting to Excel, and `soffice` checks what it writes automatically. What bit, in the order it was found:
- **A third of the entries in real documents have a data descriptor.** Measured over 49
  real documents (859 entries): 271 carry flag `0x08`, meaning the local header in
  front of the data holds no size at all, and LibreOffice writes one on **every** entry.
  So sizes and CRC come from the central directory at the end of the file and the local
  header is read only to find where the data begins -- which is also why a plain "read
  the headers in order" reader, the obvious one, would have failed a third of the files
  it was tried on. The same measurement bounded the scope: every entry stored or deflated,
  none encrypted, none zip64, none with a name that leaves its folder. Everything else is a
  refusal that names the feature.
- **`soffice --headless` is an oracle, and the plan had said it could only be done by
  hand.** 0.56 s a conversion, `.csv` to `.xlsx` and back with accents and commas intact.
  It needs a `HOME` of its own (`Environment: { HOME }` on the `Exec`) so it does not write
  a profile into the developer's. The reader test uses it for a real producer's file; the
  writer, when it exists, can be checked by converting what it wrote.
- **The hostile archives are built in JavaScript, and the point is what they are built
  from.** A gzip member is a 10-byte header (GLib's, with no name field), a raw deflate
  stream and an 8-byte trailer that begins with the CRC-32 -- so `Gzip.Compress` hands the
  builder both, and no zip code of ours checks zip code of ours. `unzip -t` accepts the
  builder's output, which is asserted so that a refusal is known to be the defect.
- **With the name check taken out the hostile entries were written outside the
  destination.** That is the mutation that proves the test, and the reason the hostile
  archives name paths inside `SCRATCH`: `../evil.txt` landed beside the folder and an
  absolute name landed where it said. A test of a path-traversal check whose bad entry
  points at somewhere real is a test that does the damage when it goes red.
- **A zip is read from a copy, up to 32 MiB.** Mapping a file another program may truncate
  is a `SIGBUS` that ends the process, which no `try` catches; a bigger archive is mapped
  and the risk is stated in the verb's comment and the page. Nothing here calls back, so a
  worker has `Zip`, and `testTask` opens and reads an archive in one.
- **Excel's serial 1 to 60 are a day out in `examples/sheets`, on purpose.** The format
  counts a 29 February 1900 that never existed, and an epoch of 30 December 1899 gets every
  serial from 61 on right and everything before it wrong by one. The reader says so in a
  comment and the test asserts 61, not 59.

**The writer (stage 3) is `lib/xlsx/Xlsx.js`** -- it was `examples/clients/Excel.js` until the
application needed it and it became a library -- and `examples/clients` is its caller: it is a
workbook's parts, an *Export* button writes what the list shows, and the suite holds the result to
three programs that did not write it. What bit:
- **`GZlibCompressor` answers *Need more input* as an error, exactly as the decompressor does.**
  Called with nothing left and not at the end it returns `G_IO_ERROR_PARTIAL_INPUT`, which is a request
  for the next block; `AddFile`'s first loop took it for a failure and **every file past 64 KB failed
  with "could not be compressed"**, while `Add` (which hands the whole input over with `AT_END`) was fine
  -- the two paths shared a converter and not a loop, so only the streamed one hit it.
- **65,534 entries and not 65,535.** `0xFFFF` in the end record is the zip64 sentinel, so an archive
  of exactly that many already needs the zip64 record -- and the reader refuses it for that reason.
- **The 4 GiB limit is asked of every block and not only of where an entry starts.** An entry
  that began below it and ended past it was finished with its offsets cut to 32 bits and answered
  as good; `unzip -t` said otherwise. A stored file is measured first, so nothing is written; a
  compressed one cannot be. The streamed half was tested in a build whose `ZIPW_MAX` was 1 MiB,
  since nobody wants a suite that writes 4 GiB.
  The test writes 65,534 and reads them back; the entry after is refused.
- **`g_utf8_validate` stops at a NUL and calls the name invalid**, so the NUL has to be asked for first or
  a hostile name is refused with the wrong sentence.
- **`soffice`'s CSV filter writes a number as the number it is**, not as the cell shows it: `1234.50`
  with the style `0.00` exports as `1234.5`. The money *format* is only visible in the HTML export
  (`sdnum="1033;0;0.00"`, `>1234.50<`). It also needs `LC_ALL=C` -- on a Spanish desktop the booleans come
  out `VERDADERO` and the decimals with commas -- and a `HOME` of its own, or it writes a profile into the
  developer's. `-1` as the last token of the filter exports every sheet, one file each.
- **A date written as text passes every reader that shows values**, and that was found by putting the
  defect back: `ExampleExcel` stayed green with `2024-03-01` written as an inline string, because a CSV, the
  sheet reader and the eye all show the same ten characters. What tells them apart is the cell -- a number,
  with a date style -- so the test reads `xl/worksheets/sheet1.xml` and asserts the serials, worked out from the
  calendar in the test and not by the writer (45352, 36525, 36585, 46297, 45657).
- **A test that runs an example which keeps a database runs it in the developer's configuration**
  unless told otherwise. `examples/clients` writes `~/.local/share/io.github.getbintana.Clients/clients.db`, so
  `ExampleClientsExport` gives the child `HOME` and `XDG_CONFIG_HOME` of its own, and then reads *that* database
  to check the workbook against -- a source `Xlsx` had no hand in. The example takes a path as its argument
  to export and quit, and hides its window before it is shown (`Form_Open` runs before `Show()` returns), so a
  suite run takes no focus. Rows are compared by name and not by position: the list is ordered with
  `Locale.Compare`, which is the desktop's order and not CI's.
- **Excel holds a number as a double**, so a `Decimal` past fifteen significant digits does not survive the trip;
  the alternative, writing it as text, is a column nobody can sum. It is Excel's limit and `Xlsx` says so.

Three defects were put back in the writer and each went red (names unchecked, a streamed entry not flagged as
having a descriptor, `Abort` leaving its temporary). `Xlsx.js` was first written as strings, with an escaper of its
own; it builds every part with `Xml` now (see *Xml and Record* below for what that found), and the defects put back
in it were money without its style and a date as text -- the last one only went red once the XML assertions were
added -- and leaving out its `clean()`, which now fails loudly instead of writing a corrupt workbook.

`examples/sheets` is the caller: an `.xlsx` read in a `Task` and shown in a
`TableView` in its on-demand mode, so a hundred thousand rows are arrays of values and a
screenful of widgets. Its reader is tested (`ExampleSheets`); the window was checked by a
screenshot on an `Xvfb`.

**Reading became a library too (`Xlsx.Read`, `ReadSheet`, `Sheets`), and the example now
calls it.** It started in `examples/sheets` because a viewer needed it and a reader was
not what the library promised; an application that imports a customer's workbook needed
the same four parts put together, and a second copy of that logic is a second set of
bugs. What the move settled:
- **A cell arrives typed.** Text is a string, a number is a number (a spreadsheet keeps
  it as a double, so `1234.50` is `1234.5`), a boolean is `true`/`false`, and a date --
  a serial whose meaning is a style -- is text, `YYYY-MM-DD` or with its time. The cell's
  own type decides and nothing is guessed from how a value looks, which is the one thing
  this format has and a CSV does not. An earlier version answered every cell as the text
  the file held; that made an importer parse `"01234"` and guess again, and a viewer is
  the one caller that wanted strings all along. `examples/sheets` now `String`s each cell
  for the table.
- **The example's 200,000 by 1,000 cap became an option, not a rule.** The library
  reads to the format's own grid (1,048,576 by 16,384, Excel's) unless the caller asks
  for less, and answers `Truncated` so a viewer can say *only the first part*. A row or
  cell outside the grid is a malformed workbook and is refused by name, where the old
  reader stopped at its own ceiling and knew only that it had.
- **A read can be stopped.** `Read` and `ReadSheet` take a trailing `Cancellable` and
  check it between rows; `SheetReader` hands `this.Cancellable`, so opening another file
  -- `Task.Stop` -- ends a parse nobody is waiting for instead of finishing it and
  throwing the answer away.
- **Merges, hidden rows and columns, and formulas are reported.** `<mergeCells>`,
  `hidden` on a row or a `<col>` range and `<f>` become `Merges`, `HiddenRows`,
  `HiddenColumns` and `Formulas`, because an import has to decide about them and a
  viewer has to draw them. `FillMerges: true` copies the top-left across the range, the
  file storing a merged value once; formulas are never evaluated, and `Rows` keeps the
  value the saving program cached.
- **What a file is, is the workbook's decision and not `Zip`'s.** A customer's `.xls`,
  a workbook protected with a password and a Word document are all OLE containers, and
  the first thing that fails on one is `Zip.Open`. The identification is in `Xlsx.open`,
  using the desktop's content type (`File.Info`), so `Zip` stays a container reader with
  no Excel in it; an `.xlsx` that is not a zip is told it is damaged or protected.
- **A shared string is read in document order** (`t` directly or inside `r`, `rPh`
  skipped), and not as two passes over the children: the two-pass version read every
  direct `<t>` and then every run, so a `<t>` written after a run came out first.
- **A relationship id and a sheet name can be `__proto__`.** The reader's
  `rId` -> target table and the writer's duplicate-name check are plain objects, so
  both are keyed with a prefix: without it a workbook whose relationship is called
  `__proto__` fell back to `sheet1.xml` silently, and two sheets called `__proto__`
  were not refused as duplicates. Both are in the tests.
- **`tests/xlsx` builds a workbook by hand** (`zipBuild`, a copy of the builder the
  widget suite uses) so the reader is held to the format even when the examples are not beside
  the suite: shared strings, a sheet whose file name is not its position, an absolute
  relationship target, absent rows and cells, the 1904 epoch, built-in and custom date
  formats, a hidden row and column, a merge and a formula. A round trip through
  `Xlsx.Write` says the two halves agree; it does not say the file is an `.xlsx`.
- **And a real producer closes the circle.** When `soffice` is on the machine the test
  converts a CSV to `.xlsx` with it and reads the result back: shared strings and the
  deflate stream are LibreOffice's, not this repository's, and the values are checked as
  the types they are. The check is skipped, by name, where `soffice` is not installed.
