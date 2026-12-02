/*
 * A member that went or was renamed, called the way a program written before
 * the rename calls it, and left uncaught: the error report names what to
 * write instead. The argument says which mistake to make -- an uncaught error
 * ends the run, so there is one per run.
 */
function Main() {
    const which = Application.Arguments[0];
    if (which === "global")   Text.Escape("a < b");
    if (which === "object")   Object.keys({});
    if (which === "instance") { const toast = Toast.New("Saved"); toast.Error(); }
    if (which === "prototype") { const bag = { a: 1 }; bag.hasOwnProperty("a"); }
    if (which === "path")     File.Join("a", "b");
    if (which === "call")     Exec(["true"]);
    if (which === "unknown")  Text.Nonsense("a");
    Console.WriteLine(`nothing called for ${which}`);
}
