/*
 * One sheet of an `.xlsx`, read in a thread of its own.
 *
 * **The reading is `Xlsx`, the library.** An `.xlsx` is a zip of XML parts and the
 * sheet is not self-contained -- the cells hold numbers that mean a string (an
 * index into `sharedStrings.xml`), a date (a serial whose meaning is in
 * `styles.xml`) or a boolean, and which of the `worksheets/sheetN.xml` files is
 * "the second sheet" is in `workbook.xml` and its relationships -- and that whole
 * job is `Xlsx.ReadSheet`. What is this file's job is *where* it runs: a big sheet
 * is seconds of parsing, and seconds of parsing on the window's thread is a window
 * that does not move. So the read is a `Task`.
 *
 * **`Xlsx` is imported by name**, because a worker loads the file of the task class
 * and what that file imports, and nothing else: a name from `SheetForm.js` is not
 * in the worker.
 *
 * **`this.Cancellable` goes last**, so `Stop()` -- opening another file or another
 * sheet while this one is still parsing -- ends the read between rows instead of
 * finishing a sheet nobody is waiting for.
 *
 * The limits are the viewer's: `TableView` in its on-demand mode holds no rows, but
 * the rows still travel from this thread to the window in one message, so this asks
 * for the first 200,000 by 1,000 and says so (`Truncated`) rather than building a
 * message that a sheet of a million rows would make unreasonable.
 */
import { Xlsx } from "xlsx";

export class SheetReader extends Task {

    Run(msg) {
        /* The tab names, when the window already knows them for this file: one
         * less open of the container for every sheet after the first. */
        const names = msg.names && msg.names.length ? msg.names : Xlsx.Sheets(msg.path);
        const index = Math.min(Math.max(Number(msg.sheet) || 0, 0), names.length - 1);
        const sheet = Xlsx.ReadSheet(msg.path, index,
                                     { MaxRows: 200000, MaxColumns: 1000 }, this.Cancellable);

        return {
            sheets:    names,
            current:   index,
            rows:      sheet.Rows,
            width:     sheet.Width,
            truncated: sheet.Truncated,
        };
    }
}
