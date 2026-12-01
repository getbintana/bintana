/*
 * Console through pipes, in both hosts: tests/headless.sh feeds stdin, keeps
 * stdout and stderr apart, and compares each with expected-*.txt. Nothing is a
 * terminal here, so the status line and the styles must leave no trace.
 */
function Main() {
    Console.Write("first:", Console.ReadLine(), ";");
    Console.WriteLine("rest:" + JSON.stringify(Console.ReadAll()));
    Console.Status("never drawn");
    Console.Error("no such file:", "x.csv");
    Console.WriteLine("facts:" + [Console.OutputIsTerminal, Console.InputIsTerminal, Console.ErrorIsTerminal,
                      Console.Width, Console.Colors].join(","));
    Console.WriteLine("style:" + Console.Style("plain", "bold red"));
    Console.WriteLine("end:" + Console.ReadLine());
    Console.Status();
}
