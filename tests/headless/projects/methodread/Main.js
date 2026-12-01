/*
 * A method of a global read as if it were a property, for `bintana check` to
 * name: a member of the function, an index, a `for…of` -- the shapes a
 * property that became a method leaves behind. Then what is not that: the
 * call itself, the method handed on, its own `call`, and a property.
 */
function Main() {
    const count = Printer.Names.length;
    const first = Screen.Monitors[0];
    for (const g of Application.Globals) Console.WriteLine(g);

    const names = Printer.Names();
    const escaped = ["a"].map(Text.EscapeMarkup);
    const again = Application.Globals.call(Application);
    const papers = Printer.Papers.A4;
    Console.WriteLine(count, first, names, escaped, again, papers);
}
