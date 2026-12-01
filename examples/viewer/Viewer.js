/*
 * An image viewer: a folder on the left, one picture on the right.
 *
 * What it is here to show is `Picture`, and in particular the one thing that is
 * not obvious about it -- **`Fit` and `Zoom` answer two different questions**:
 *
 *   Fit    what to do with the room there is       (a picture on a form)
 *   Zoom   how big to be, whatever the room is     (a picture in a Scroller)
 *
 * A viewer needs the second, because scrolling around a photograph means the
 * picture is bigger than the window. So *fit to window* here is not a mode the
 * widget has: it is a zoom this works out from the room, which is what every
 * image viewer does and the reason `Picture` publishes `SourceWidth`.
 *
 * **The view is arranged, and the picture expands in it.** A `Scroller` with
 * no `Arrangement` lays its child out by coordinates, at the child's own
 * minimum: the picture sat at the top left, and with the zoom off (`Fit`)
 * there was no room for it to fit into. Arranged `Vertical`, the picture is
 * given the whole view -- which `Fit` fills, cropping or letterboxing -- and
 * a zoomed one is drawn at its zoom in the middle of it, or scrolls once it is
 * bigger.
 *
 * ## A picture as a value
 *
 * What the `Picture` shows is a `Bitmap` (`Shown.Source`), not a path: the
 * file is read once with `Bitmap.Load`, and turning, mirroring and cropping
 * are `Rotate`, `Flip` and `Crop`, each answering a **new** bitmap and leaving
 * the one it was asked of alone. So *Back to the file* is the first bitmap,
 * kept, and nothing is read again; *Save a copy* writes the one on screen as
 * a PNG (`Save`) and never touches the file it came from.
 *
 * The strip along the bottom is the folder as thumbnails, each the picture
 * `Scale`d to the strip's height and shown in a `Picture` of its own. They are
 * made **one per turn of the loop** (`Timer.After(0, …)`), so a folder of
 * three hundred photographs fills in while the window keeps answering,
 * instead of freezing it for the time three hundred decodes take.
 *
 * Run it with no arguments and it shows the folder it ships with; pass a folder
 * on the command line, press the button, or **drop a file or a folder on the
 * window** (`AcceptFiles` in the `.form`, `Form_FileDrop` below), and it shows
 * that one instead.
 */
"use strict";

/* What GdkTexture reads. SVG is not among them -- that is the pixbuf loaders'
 * business, which is how an `Image` draws a scalable icon and a `Picture`
 * does not. */
const SHOWS = ["png", "jpg", "jpeg", "webp", "tiff", "tif", "bmp"];

const ZOOM_STEP = 1.25;
const ZOOM_MIN  = 0.05;
const ZOOM_MAX  = 20;
const THUMB_H   = 80;

class Viewer extends Form {

    files = [];
    at    = -1;

    Form_Open() {
        /* Values and not prose: `PropertyOptions` is the runtime's own answer to
         * what `Fit` accepts, so this list cannot drift from what the setter
         * takes -- and putting the words in the .form would have sent them
         * through the catalogue, where a translated "Cover" is a value the
         * runtime refuses. */
        CmbFit.Items = Shown.PropertyOptions("Fit");
        CmbFit.Text  = "Contain";

        const given = Application.Arguments.find((a) => !a.startsWith("--"));
        this.open(given || File.Join(Application.Directory, "images"));
        if (Application.Arguments.includes("--selftest")) Timer.After(0, () => this.selfTest());
    }

    /* --- the folder -------------------------------------------------------- */

    open(folder) {
        if (!File.IsDir(folder)) {
            Message.Error("{0} is not a folder.", folder);
            return;
        }
        this.folder = folder;
        /* `Locale.Compare` and not a bare `sort()`: these names go straight into
         * a list somebody reads, and a plain sort files every accented one after
         * Z. See `examples/contacts`. */
        this.files  = Directory.List(folder)
                         .filter((f) => SHOWS.includes(File.Extension(f).toLowerCase()))
                         .sort(Locale.Compare);

        Files.Items = this.files;
        this.Text = File.Name(folder);
        this.thumbnails();

        if (!this.files.length) {
            Shown.Source = null;
            this.edits(false);
            LblAbout.Text = Locale.Text("No images in {0}", File.Name(folder));
            return;
        }
        this.showAt(0);
    }

    BtnOpen_Click() {
        Dialog.SelectFolder(Locale.Text("Choose a folder of images"),
                            (folder) => this.open(folder));
    }

    /*
     * **A file dropped on the window, which is the gesture people try first.**
     * `AcceptFiles` is on the form itself, in the `.form`, so anywhere in the
     * window takes it -- and dropping a *picture* means its folder, positioned on
     * that picture, because a viewer with one image in it is not a viewer. A
     * folder means itself.
     *
     * Only the first of several is used: dropping a selection of twenty photos
     * onto a viewer means "show me these", and what this shows is a folder, so
     * the honest reading is the folder they are in.
     */
    Form_FileDrop(paths) {
        const first = paths[0];

        if (File.IsDir(first)) {
            this.open(first);
            return;
        }

        this.open(File.Directory(first));

        const at = this.files.indexOf(File.Name(first));
        if (at >= 0) this.showAt(at);
        else LblAbout.Text = Locale.Text("{0} is not an image this can show",
                                              File.Name(first));
    }

    /* --- one image --------------------------------------------------------- */

    showAt(index) {
        if (index < 0 || index >= this.files.length) return;

        this.at = index;
        Files.Index = index;      /* the list follows, whoever moved */

        try {
            this.original = Bitmap.Load(File.Join(this.folder, this.files[index]));
        } catch (e) {
            /* A file this cannot read is not a reason to stop: say so, leave the
             * frame empty, and let the next one be chosen. */
            this.original = null;
            Shown.Source = null;
            this.edits(false);
            LblAbout.Text = e.message;
            return;
        }
        this.show(this.original);
        this.mark();
    }

    /* A bitmap on the screen, fitted; anything but the file's own is an edit. */
    show(bitmap) {
        this.bitmap = bitmap;
        Shown.Source = bitmap;
        this.edits(true);
        BtnUndo.Enabled = BtnSave.Enabled = bitmap !== this.original;
        this.fit();
    }

    edits(on) {
        for (const b of [BtnLeft, BtnRight, BtnMirror, BtnSquare]) b.Enabled = on;
        if (!on) BtnUndo.Enabled = BtnSave.Enabled = false;
    }

    /* --- editing: each answers a new bitmap -------------------------------- */

    BtnLeft_Click()   { this.show(this.bitmap.Rotate(270)); }
    BtnRight_Click()  { this.show(this.bitmap.Rotate(90)); }
    BtnMirror_Click() { this.show(this.bitmap.Flip(true)); }

    /* The largest square in the middle: what a profile picture wants. */
    BtnSquare_Click() {
        const b = this.bitmap, side = Math.min(b.Width, b.Height);
        this.show(b.Crop((b.Width - side) / 2, (b.Height - side) / 2, side, side));
    }

    BtnUndo_Click() { this.show(this.original); }

    BtnSave_Click() {
        const name = File.BaseName(this.files[this.at]);
        Dialog.SaveFile(Locale.Text("Save a copy"),
                        { Folder: this.folder, Name: `${name}-edited.png`,
                          Filters: [[Locale.Text("PNG images"), "*.png"]] },
                        (path) => this.saveCopy(path));
    }

    saveCopy(path) {
        try {
            this.bitmap.Save(path);
        } catch (e) {
            Message.Error("Could not save {0}:\n{1}", path, e.message);
            return;
        }
        Toast.New(Locale.Text("Saved {0}", File.Name(path))).Show();
        if (File.Directory(path) === this.folder) {
            const shown = this.at;
            this.open(this.folder);
            this.showAt(shown);
        }
    }

    /* --- the strip --------------------------------------------------------- */

    /*
     * A thumbnail per file, one per turn of the loop. `gen` is which folder
     * the strip is for: opening another while this one is still filling must
     * not let the old one's turns go on adding pictures to the new strip.
     */
    thumbnails() {
        Strip.Clear();
        this.thumbs = [];
        const gen = this.gen = (this.gen || 0) + 1;
        const next = (i) => {
            if (gen !== this.gen || i >= this.files.length) return;
            /* **A `Picture` asks for no room of its own** -- it is made to fill
             * whatever it is given -- so in a row laid out at its children's
             * size it comes out 0 × 0. A thumbnail says how big it is. */
            const pic = new Picture();
            pic.Tooltip = this.files[i];
            pic.Width = pic.Height = THUMB_H;
            try {
                const b = Bitmap.Load(File.Join(this.folder, this.files[i]));
                const thumb = b.Scale(Math.max(1, Math.round(b.Width * THUMB_H / b.Height)), THUMB_H);
                pic.Source = thumb;
                pic.Width = thumb.Width;
            } catch (e) {
                pic.Tooltip = `${this.files[i]}: ${e.message}`;
            }
            pic.On("MouseUp", () => this.showAt(i));
            Strip.Add(pic);
            this.thumbs.push(pic);
            if (i === this.at) this.mark();
            Timer.After(0, () => next(i + 1));
        };
        Timer.After(0, () => next(0));
    }

    /* The thumbnail of the picture on screen, marked. */
    mark() {
        (this.thumbs || []).forEach((t, i) => { t.Opacity = i === this.at ? 1 : 0.55; });
    }

    Files_Select() {
        if (Files.Index >= 0 && Files.Index !== this.at)
            this.showAt(Files.Index);
    }

    BtnPrev_Click() { this.showAt(this.at - 1); }
    BtnNext_Click() { this.showAt(this.at + 1); }

    /* --- fit, which is a zoom ---------------------------------------------- */

    /*
     * The room is waited for, not timed: `Allocated` is the frame GTK gives the
     * view a rectangle, where this used to be a bounded retry. The image's own
     * size may not have decoded yet, so that half still asks again.
     */
    fit(tries = 25) {
        const room = View.Bounds();
        if (room.Width && room.Height) {
            this.fitImage(tries);
            return;
        }
        View.On("Allocated", () => this.fitImage(tries));
    }

    fitImage(tries) {
        const room = View.Bounds();
        const w = Shown.SourceWidth, h = Shown.SourceHeight;

        if (!w || !h) {
            if (tries > 0) Timer.After(20, () => this.fitImage(tries - 1));
            return;
        }
        this.zoomTo(Math.min(room.Width / w, room.Height / h));
    }

    zoomTo(zoom) {
        Shown.Zoom = Math.min(Math.max(zoom, ZOOM_MIN), ZOOM_MAX);
        this.retitle();
    }

    /* The zoom, or with none the `Fit` that sizes it: "0%" said nothing. */
    retitle() {
        if (!Shown.SourceWidth) return;

        LblAbout.Text = Locale.Text("{0}  ·  {1} x {2}  ·  {3}",
                                         this.files[this.at] || "",
                                         Shown.SourceWidth,
                                         Shown.SourceHeight,
                                         Shown.Zoom ? `${Math.round(Shown.Zoom * 100)}%`
                                                    : Shown.Fit);
    }

    /*
     * The scale the picture is drawn at: its zoom, or with none the one its
     * `Fit` gives it in the room there is. Zooming in from a fit starts from
     * what is on the screen -- from `Zoom` alone, which is `0` then, it jumped
     * to the smallest zoom there is.
     */
    scale() {
        if (Shown.Zoom) return Shown.Zoom;

        const room = View.Bounds();
        const w = Shown.SourceWidth, h = Shown.SourceHeight;
        if (!w || !h) return 1;

        const across = room.Width / w, down = room.Height / h;
        switch (Shown.Fit) {
        case "Cover":     return Math.max(across, down);
        case "ScaleDown": return Math.min(1, across, down);
        default:          return Math.min(across, down);
        }
    }

    BtnFit_Click() { this.fit(); }
    BtnOne_Click() { this.zoomTo(1); }
    BtnIn_Click()  { this.zoomTo(this.scale() * ZOOM_STEP); }
    BtnOut_Click() { this.zoomTo(this.scale() / ZOOM_STEP); }

    /*
     * `Fit` matters only while there is no zoom -- with one, the picture is the
     * size the zoom makes it and there is nothing left to fit. So choosing a fit
     * gives the room back its say.
     */
    CmbFit_Select() {
        Shown.Zoom = 0;
        Shown.Fit  = CmbFit.Text;
        this.retitle();
    }

    Form_KeyPress(key) {
        switch (key) {
        case "Left":  case "Up":    this.BtnPrev_Click(); return true;
        case "Right": case "Down":  this.BtnNext_Click(); return true;
        case "plus":  case "equal": this.BtnIn_Click();   return true;
        case "minus":               this.BtnOut_Click();  return true;
        case "0":                   this.BtnOne_Click();  return true;
        case "f":                   this.fit();           return true;
        default: return false;
        }
    }

    /* --- --selftest -------------------------------------------------------- */

    /*
     * The edits, measured on the 900 × 300 picture the example ships: a turn
     * swaps the sides, the middle square is 300 × 300, a mirror twice is the
     * picture it started as, *Back to the file* is the file's own bitmap, and
     * a copy saved is the picture on screen. Then the strip: one thumbnail
     * per file, each the strip's height.
     */
    selfTest() {
        Application.OnError = (message) => {
            Logger.Error(`viewer: ${message}`);
            Application.Quit(1);
        };
        const wrong = [];
        const check = (what, ok) => { if (!ok) wrong.push(what); };
        const size = () => `${Shown.SourceWidth}x${Shown.SourceHeight}`;

        this.showAt(this.files.indexOf("wide.png"));
        check(`the picture is shown as it is (${size()})`, size() === "900x300");
        check("with nothing to undo or save", !BtnUndo.Enabled && !BtnSave.Enabled);

        BtnRight.Click();
        check(`a turn swaps the sides (${size()})`, size() === "300x900");
        check("and is an edit", BtnUndo.Enabled && BtnSave.Enabled);
        BtnLeft.Click();
        BtnMirror.Click();
        BtnMirror.Click();
        check("a mirror twice is the picture it started as",
              this.bitmap.ToPng().Equals(this.original.ToPng()));
        BtnSquare.Click();
        check(`the middle square (${size()})`, size() === "300x300");

        const copy = File.Join(Environment.TempDirectory, `viewer-selftest-${Environment.ProcessId}.png`);
        this.saveCopy(copy);
        const saved = Bitmap.Load(copy);
        check("a copy saved is the picture on screen", saved.Width === 300 && saved.Height === 300);
        File.Delete(copy);
        check("and the file it came from is untouched",
              Bitmap.Load(File.Join(this.folder, "wide.png")).Width === 900);

        BtnUndo.Click();
        check(`back to the file (${size()})`, size() === "900x300" && !BtnUndo.Enabled);

        const finish = () => {
            check(`a thumbnail per file (${this.thumbs.length} of ${this.files.length})`,
                  this.thumbs.length === this.files.length);
            check("each the strip's height",
                  this.thumbs.every((t) => t.SourceHeight === THUMB_H));
            check("and drawn that size, not 0 × 0",
                  this.thumbs.every((t) => t.Bounds().Height === THUMB_H && t.Bounds().Width > 0));
            Console.WriteLine(wrong.length ? `viewer: wrong: ${wrong.join("; ")}` : "viewer: ok");
            Application.Quit(wrong.length ? 1 : 0);
        };
        const wait = (left) => {
            const laid = this.thumbs.length === this.files.length &&
                         this.thumbs.every((t) => t.Bounds().Height > 0);
            if (laid || left === 0) finish();
            else Timer.After(50, () => wait(left - 1));
        };
        wait(100);
    }
}
