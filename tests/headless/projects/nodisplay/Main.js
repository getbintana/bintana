/*
 * The members of Application that ask the desktop, in a `main`: both hosts
 * must have them and answer what the documentation says a program with no
 * display gets. tests/headless.sh compares the output with expected.txt.
 */
function Main() {
    const inhibit = Application.Inhibit("a backup");
    inhibit.Release();
    const refused = (fn) => { try { fn(); return false; } catch (e) { return true; } };
    Console.WriteLine("inhibit:", inhibit.Active, JSON.stringify(inhibit.By));
    Console.WriteLine("icons:", Application.HasIcon("folder"), JSON.stringify(Application.Icons("folder")));
    Console.WriteLine("theme:", JSON.stringify(Application.Theme), JSON.stringify(Application.DecorationLayout));
    Application.Theme = "dark";
    Console.WriteLine("theme set:", Application.Theme, "refused:", refused(() => { Application.Theme = "blue"; }));
    Application.IconFolders = [];
    Console.WriteLine("folders:", JSON.stringify(Application.IconFolders), "second:", Application.OnSecondInstance);
    Console.WriteLine("refusals:", refused(() => Application.Inhibit()), refused(() => Application.HasIcon(3)),
                      refused(() => { Application.OnSecondInstance = 5; }));
}
