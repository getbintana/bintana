/*
 * Console through pipes, in both hosts: tests/headless.sh feeds stdin, keeps
 * stdout and stderr apart, and compares each with expected-*.txt. Nothing is a
 * terminal here, so the status line and the styles must leave no trace.
 */
function Main() {
    Console.Write("first:", Console.ReadLine(), ";");
    print("rest:" + JSON.stringify(Console.ReadAll()));
    Console.Status("never drawn");
    Console.Error("no such file:", "x.csv");
    print("facts:" + [Console.IsTerminal, Console.InputIsTerminal, Console.ErrorIsTerminal,
                      Console.Width, Console.Colors].join(","));
    print("style:" + Console.Style("plain", "bold red"));
    print("end:" + Console.ReadLine());
    Console.Status();
}
