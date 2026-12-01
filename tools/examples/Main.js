/*
 * tools/examples: writes `examples/README.md` from `examples/tour.json`.
 *
 *   tools/examples.sh            write it
 *   tools/examples.sh --check    say whether the tour is whole and the page is
 *                                what it says, writing nothing
 *
 * The tour and the descriptions are the sources; the page is what they turn
 * into (`Tour.js`). `tests/api.sh` runs the same check.
 */
function Main() {
    const args  = Application.Arguments;
    const check = args.includes("--check");
    const root  = args.find((a) => !a.startsWith("--")) ||
                  File.Directory(File.Directory(Application.Directory));
    const path  = File.Join(root, "examples", "README.md");

    const problems = tourProblems(root);
    if (problems.length) {
        for (const p of problems) Console.WriteLine(`  ${p}`);
        Console.WriteLine(`examples: ${problems.length} wrong in the tour`);
        Application.Quit(1);
        return;
    }
    const want  = tourReadme(root);
    const count = tourCount(root);

    if (check) {
        const got = File.Exists(path) ? File.Load(path) : "";
        if (got !== want) {
            Console.WriteLine("examples/README.md: not what the tour says -- run tools/examples.sh");
            Application.Quit(1);
            return;
        }
        Console.WriteLine(`examples: ${count.examples} examples in ${count.chapters} chapters, ` +
              "and the README says so");
        Application.Quit(0);
        return;
    }

    File.Save(path, want);
    Console.WriteLine(`examples/README.md: written, ${count.examples} examples in ` +
          `${count.chapters} chapters`);
    Application.Quit(0);
}
