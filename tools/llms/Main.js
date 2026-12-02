/*
 * tools/llms: writes `llms-full.txt`, the runtime's own documentation in one
 * file for an agent that would rather read once than fetch seven times.
 *
 *   tools/llms.sh            write it
 *   tools/llms.sh --check    say whether it is what this would write
 *
 * It is a concatenation and nothing else: every part is already written, and a
 * copy that is edited is a second description. `llm.txt` is the index a person
 * or a model starts from; this is the whole of what it points at.
 */
const LLMS_PARTS = [
    "AGENTS.md",
    "docs/agents/documentation.md",
    "docs/agents/build-and-tools.md",
    "docs/agents/runtime.md",
    "docs/agents/lifetimes.md",
    "docs/agents/quickjs.md",
    "docs/agents/modules.md",
    "docs/agents/testing.md",
    "docs/agents/profiling.md",
    "docs/agents/layout.md",
    "docs/agents/widgets.md",
    "docs/agents/tables.md",
    "docs/agents/ide.md",
    "docs/agents/data.md",
    "docs/agents/drawing.md",
    "docs/agents/media-desktop.md",
    "docs/agents/network.md",
    "docs/agents/i18n.md",
    "docs/agents/packaging.md",
    "docs/notes/charts.md",
    "docs/notes/crypto-gzip.md",
    "docs/notes/drawing-document.md",
    "docs/notes/ide-completion.md",
    "docs/notes/library-promotion.md",
    "docs/notes/probe.md",
    "docs/notes/task-threads.md",
    "docs/notes/zip-xlsx.md",
    "docs/architecture.md",
    "docs/extending.md",
    "docs/plugins.md",
    "docs/installing.md",
    "docs/testing.md",
    "docs/ide-internals.md",
    "docs/llm/issues.md",
];

function llmsText(root) {
    const out = [
        "# Bintana, in full",
        "",
        "The runtime's own documentation, concatenated by `tools/llms.sh` from",
        "the files `llm.txt` points at. The public surface as data is",
        "`api.json`, which is generated and is not repeated here.",
        "",
    ];

    for (const part of LLMS_PARTS) {
        out.push("", "---", "", `# ${part}`, "", File.Load(Path.Join(root, part)));
    }
    return `${new Regex(/\n{3,}/g).Replace(out.join("\n"), "\n\n").trimEnd()}\n`;
}

function Main() {
    const args  = Application.Arguments;
    const check = args.includes("--check");
    const root  = args.find((a) => !a.startsWith("--")) ||
                  Path.Parent(Path.Parent(Application.Directory));
    const path  = Path.Join(root, "llms-full.txt");
    const want  = llmsText(root);

    if (check) {
        const got = File.Exists(path) ? File.Load(path) : "";
        if (got !== want) {
            Console.WriteLine("llms-full.txt: not what the sources say -- run tools/llms.sh");
            Application.Quit(1);
            return;
        }
        Console.WriteLine("llms: llms-full.txt is what the sources say");
        Application.Quit(0);
        return;
    }

    File.Save(path, want);
    Console.WriteLine("llms-full.txt: written");
    Application.Quit(0);
}
