/*
 * The examples' tour: `examples/tour.json`, read, checked and written out as
 * `examples/README.md`.
 *
 * The order the examples are read in is a property of the set and not of any
 * one example, so it lives in one file beside them: chapters in order, each
 * with its examples in order and a level (`basic`, `intermediate`,
 * `advanced`). The IDE's *Open an example* reads the same file; what an
 * example *is* stays in its own `project.btp`'s `description`, which both
 * the IDE and the README quote, so it is written once.
 *
 * A chapter's title and the level names carry their translations in the file
 * itself (`{ "en": …, "es": … }`): the IDE's extractor reads code and forms,
 * not JSON, and a catalogue entry nobody's code says comes back obsolete at
 * the next `msgmerge`.
 *
 * Shared by `tools/examples` (which writes the README) and `tests/api` (which
 * fails while an example is missing from the tour or the README is stale), so
 * every top-level name here starts with `tour`.
 */

const TOUR_LEVELS = ["basic", "intermediate", "advanced"];

/* Every folder of `examples/` that is a project, sorted. */
function tourFolders(root) {
    const dir = File.Join(root, "examples");
    return Directory.List(dir).sort().filter((n) =>
        File.IsDir(File.Join(dir, n)) && File.Exists(File.Join(dir, n, "project.btp")));
}

/* What `project.btp` says the example is, and whether it is a console one. */
function tourManifest(root, name) {
    try {
        const btp = File.LoadJson(File.Join(root, "examples", name, "project.btp"));
        return { description: typeof btp.description === "string" ? btp.description : "",
                 console: typeof btp.main === "string" };
    } catch (e) {
        return { description: "", console: false };
    }
}

/* The problems with the tour, as sentences: an empty list is a tour every
 * example is in exactly once, with a level and a description. */
function tourProblems(root) {
    const problems = [];
    let tour;
    try {
        tour = File.LoadJson(File.Join(root, "examples", "tour.json"));
    } catch (e) {
        return [`examples/tour.json does not read: ${e.message}`];
    }
    if (!Array.isArray(tour.chapters) || !tour.chapters.length)
        return ["examples/tour.json has no chapters"];

    for (const level of TOUR_LEVELS)
        if (!tour.levels || !tour.levels[level] || !tour.levels[level].en)
            problems.push(`examples/tour.json: the level "${level}" has no English name`);

    const seen = new Map();
    tour.chapters.forEach((ch, i) => {
        const where = `examples/tour.json, chapter ${i + 1}`;
        if (!ch.title || !ch.title.en) problems.push(`${where}: no English title`);
        if (!ch.about || !ch.about.en) problems.push(`${where}: no English "about"`);
        if (!Array.isArray(ch.examples) || !ch.examples.length) {
            problems.push(`${where}: no examples`);
            return;
        }
        for (const ex of ch.examples) {
            if (seen.has(ex.name))
                problems.push(`${where}: "${ex.name}" is in the tour twice`);
            seen.set(ex.name, true);
            if (!TOUR_LEVELS.includes(ex.level))
                problems.push(`${where}: "${ex.name}" has the level "${ex.level}", ` +
                              `not one of ${TOUR_LEVELS.join(", ")}`);
            if (!File.Exists(File.Join(root, "examples", ex.name, "project.btp")))
                problems.push(`${where}: "${ex.name}" is not an example folder`);
            else if (!tourManifest(root, ex.name).description)
                problems.push(`examples/${ex.name}/project.btp: no description`);
        }
    });
    for (const name of tourFolders(root))
        if (!seen.has(name))
            problems.push(`examples/${name}: in no chapter of examples/tour.json`);
    return problems;
}

/* `examples/README.md` as the tour says it: a page GitHub shows under the
 * folder, and the one the documentation links to. */
function tourReadme(root) {
    const tour = File.LoadJson(File.Join(root, "examples", "tour.json"));
    const out  = [
        "# Examples",
        "",
        "<!-- Written by tools/examples.sh from tour.json and each project.btp's",
        "     description. Edit those, then run the tool; tests/api.sh fails while",
        "     this page is not what they say. -->",
        "",
        "Every folder here is a project. Read them in the order below: each chapter",
        "starts with what is basic and ends with what is advanced, and every example",
        "says in its own files why it is written the way it is.",
        "",
        "- In the IDE, **File › Open an example** copies one into your projects",
        "  folder and opens the copy, so the original stays as it is.",
        "- From a terminal, `bintana <folder>` runs it, and `bintana ide <folder>`",
        "  opens it in the IDE. A *console* example has no window and takes its",
        "  arguments on the command line.",
        "",
    ];
    tour.chapters.forEach((ch, i) => {
        out.push(`## ${i + 1}. ${ch.title.en}`, "", ch.about.en, "",
                 "| example | level | what it shows |", "|---|---|---|");
        for (const ex of ch.examples) {
            const m     = tourManifest(root, ex.name);
            const level = tour.levels[ex.level].en + (m.console ? ", console" : "");
            const what  = m.description.split("|").join("\\|");
            out.push(`| [${ex.name}](${ex.name}/) | ${level} | ${what} |`);
        }
        out.push("");
    });
    return out.join("\n");
}

/* How many examples the tour has, for a line that says what was checked. */
function tourCount(root) {
    try {
        const tour = File.LoadJson(File.Join(root, "examples", "tour.json"));
        let n = 0;
        for (const ch of tour.chapters) n += ch.examples.length;
        return { examples: n, chapters: tour.chapters.length };
    } catch (e) {
        return { examples: 0, chapters: 0 };
    }
}
