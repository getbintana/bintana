/*
 * The names a `main` has and cannot call: each answers with what it needs and
 * the host that has it, rather than `TypeError: not a function`. The project
 * runs only in the core -- the graphical host would open the dialogs and ask
 * the desktop.
 */
function said(fn) {
    try {
        fn();
        return "accepted";
    } catch (e) {
        return e.message;
    }
}

function Main() {
    Console.WriteLine(said(() => Dialog.OpenFile("open", {}, () => {})));
    Console.WriteLine(said(() => Screen.Monitors()));
    Console.WriteLine(said(() => Screen.Width));
    Console.WriteLine(said(() => { Screen.Width = 5; }));
    Console.WriteLine(said(() => Clipboard.Copy("text")));
    Console.WriteLine(said(() => Printer.Names()));
    Console.WriteLine(said(() => Tray.Show()));
    Console.WriteLine(said(() => Notification.Send("title")));
    Console.WriteLine(said(() => Popover.Show({}, {})));
}
