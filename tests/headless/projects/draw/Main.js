"use strict";

/*
 * `Drawing` is the document half of `DrawingArea`: no widget, no display.
 * This fixture asks for the three ways out -- a PNG in memory, a PNG file and
 * a PDF -- plus a picture and a text measurement, and prints only what is
 * stable across hosts (lengths and sizes, not pixels or font metrics).
 */
function Main() {
    const dir = Path.Join(Environment.TempDirectory,
                           `bta-draw-${Environment.ProcessId}`);
    Directory.Make(dir);
    const png = Drawing.ToPng(200, 100, (p, w, h) => {
        p.Color = "#336699";
        p.Rectangle(0, 0, w, h);
        p.Fill();
        p.Color = "rgba(255,255,255,0.5)";
        p.MoveTo(0, 0);
        p.LineTo(w, h);
        p.Stroke();
        p.Image(Path.Join(Application.Directory, "mark.png"), 8, 8, 40, 24);
        p.Text("draw", 12, 70);
    });
    Console.WriteLine(`png-bytes ${png.Length > 100}`);

    const bitmap = Drawing.ToBitmap(200, 100, (p, w, h) => {
        p.Color = "#336699";
        p.Rectangle(0, 0, w, h);
        p.Fill();
        p.Color = "rgba(255,255,255,0.5)";
        p.MoveTo(0, 0);
        p.LineTo(w, h);
        p.Stroke();
        p.Text("bitmap", 12, 70);
    });
    Console.WriteLine(`bitmap ${bitmap.Width}x${bitmap.Height}`);
    Console.WriteLine(`bitmap-png ${bitmap.ToPng().Length > 100}`);

    const file = Path.Join(dir, "out.png");
    Drawing.Save(file, 200, 100, (p, w, h) => {
        p.Color = "blue";
        p.Rectangle(0, 0, w, h);
        p.Fill();
    });
    const picture = Bitmap.Load(file);
    Console.WriteLine(`png-size ${picture.Width}x${picture.Height}`);

    const pdf = Path.Join(dir, "out.pdf");
    Drawing.SavePdf(pdf, 200, 100, 1, (p, page, w, h) => {
        p.Color = "black";
        p.Text(`page ${page}`, 10, 20);
        p.Image(Path.Join(Application.Directory, "mark.png"), 10, 30, 40, 24);
    });
    Console.WriteLine(`pdf ${File.Info(pdf).Type}`);
    Console.WriteLine(`text ${Text.Width("draw") > 0}`);

    /* One glyph as the commands a type is set with: the outline is non-empty,
     * its ink is a box, its advance is the one `Text.Width` measures, and the
     * character is the same glyph as its name. Printed as booleans, so the
     * core's Sans and the desktop's own font answer alike. */
    const paren = Text.Glyph("parenleft", "Sans 10");
    Console.WriteLine(`glyph ${paren.Commands.length > 8} ${paren.XMax > paren.XMin} ` +
                      `${paren.YMax > paren.YMin} ` +
                      `${Math.abs(paren.Advance - Text.Width("(", "Sans 10")) < 0.01} ` +
                      `${Math.abs(Text.Glyph("(", "Sans 10").Advance - paren.Advance) < 0.01}`);
    Directory.DeleteTree(dir);
}
