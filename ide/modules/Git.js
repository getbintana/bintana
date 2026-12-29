/*
 * Git, as far as the IDE needs it.
 *
 * **The engine is the git CLI and not a binding**, which is the bargain
 * `Translations` already makes with `msgmerge` and `Exporter` with `tar`: ask
 * `Application.HasCommand` first, say the sentence when the tool is missing,
 * run the tool. A library would be a new dependency for something every machine
 * that has a project in git already has.
 *
 * **Everything that answers a question blocks**; everything that touches the
 * network does not. `rev-parse`, `status`, `branch` and `show` end in
 * milliseconds and go through `Exec.Wait`, which is what it was written for --
 * `git status` is its own reference page's example. `pull`, `push` and `fetch`
 * are somebody else's server and go through `Exec` into the log pane, the
 * `Runner` mould, cancellable and signalling the whole process group.
 *
 * **What it never does is authenticate.** A remote that wants a password gets
 * the system's credential helper, and when there is none the answer is a line
 * in the log pointing at the Terminal tab that has been there all along. No
 * secret is stored, which is the refusal `Video` already makes with an RTSP
 * password that never reads back.
 *
 * The IDE asks this class and this class asks git; nothing else in `ide/` runs
 * a child of its own, so where the worktree is disagreed with is one file.
 */
"use strict";

/*
 * What a remote is **never** allowed to do: ask.
 *
 * This is the practical half of *no authentication of its own*. A `git push`
 * whose remote wants a password has a tty in a terminal and does not here, so
 * it would reach for an askpass helper -- opening a window of its own from
 * inside the IDE -- or sit there waiting on a prompt nobody can see, with the
 * Stop button as the only way out and no line in the log saying why.
 *
 * `GIT_TERMINAL_PROMPT=0` makes it **fail fast and say so**, which is exactly
 * the answer the plan wants: a line in the log pointing at the Terminal tab,
 * where a person can answer a prompt like a person. A configured credential
 * helper still works -- that is a helper answering, not a prompt -- which is
 * the case somebody who has set one up expects to keep working.
 *
 * `SSH_ASKPASS_REQUIRE=never` is the same sentence to ssh, which has its own
 * idea about opening a dialog.
 */
const NO_PROMPT = {
    GIT_TERMINAL_PROMPT:  "0",
    SSH_ASKPASS_REQUIRE:  "never",
    GIT_ASKPASS:          "",
};

/* Long enough for a big repository, short enough that a hung child does not
 * take the IDE with it. `Exec.Wait` blocks the main loop: that is the whole
 * reason it is only used for questions that answer in milliseconds. */
const GIT_TIMEOUT = 8000;

/*
 * **Every path handed to git is a path, not a pattern.** `--` stops a file
 * called `-f` being a flag and does nothing about `[`, `*` or `?`: git still
 * reads what follows as a pathspec glob, so discarding `data[1].json` also
 * restored `data1.json` -- measured, and with no word about it. Every path this
 * class passes is one git itself named, so none of them is ever meant as a
 * pattern, and `-- .` is the same *here and below* read literally.
 */
const GIT_LITERAL = ["--literal-pathspecs"];

/*
 * What `status --porcelain=v1 -z` says about a path, as one letter.
 *
 * The two columns are the index and the worktree, and the IDE shows one
 * indicator per file -- so a file staged *and* then edited reads as its
 * worktree state, which is the one that answers "is there something left to
 * do". `??` is untracked and `!!` ignored, neither of which is a two-column
 * state at all.
 */
const UNTRACKED = "?";

/*
 * Whether a porcelain record carries a second path -- the name it had. With
 * `-z` that is the *next* record, in either column: `R` or `C` in the index is
 * the ordinary case, and a worktree rename (` R`, an intent-to-add file) is the
 * same shape from the other side.
 */
function porcelainRenamed(index, tree) {
    return index === "R" || index === "C" || tree === "R" || tree === "C";
}

/*
 * One path, as a line of `.gitignore`.
 *
 * **Anchored with a leading slash**, which is what says *this file, here*: a
 * pattern without one matches at every depth, so `app.css` would also ignore
 * `deep/app.css`, and `.gitignore` has no other way to say *only here*.
 *
 * **And the glob characters are escaped**, because a gitignore pattern is a
 * pattern: the file `data[1].json` ignored as written also ignores
 * `data1.json` -- the same trap the pathspecs had, one file over -- and a
 * trailing space is trimmed unless it is escaped. `\` is what gitignore has to
 * say *this is a character*.
 */
function gitignoreEntry(name) {
    const special = new Regex(/[\\*?[\]]/).Replace(name, "\\$&");
    const escaped = new Regex(/ +$/).Replace(special, (gap) => gap.Value.replaceAll(" ", "\\ "));

    return `/${escaped}`;
}

export class Git {

    /** @param {MainForm} ide */
    constructor(ide) {
        this.ide = ide;
        /* What the last `status` said: path -> letter. Kept because the tree
         * and the status bar both read it, and neither should spawn a child. */
        this.states = new Map();
        this.branchName = "";
        this.staged = 0;
        this.changed = 0;
        /* A network job while there is one, for Stop to reach. */
        this.job = null;
        /* The remotes as of the last refresh. Kept for the same reason the
         * branches are filled outside `refresh()`: the menu asks whether there
         * is anywhere to fetch from on every keystroke, and the answer costs a
         * child process. */
        this.remoteNames = [];
    }

    /* --- what this machine and this project can do -------------------------- */

    /*
     * Whether git is installed at all, asked once per run of the IDE.
     *
     * A fact about the machine, and the machine does not grow a git while the
     * IDE is open -- the same reason `Styles` reads the theme once.
     */
    get available() {
        if (this.hasGit === undefined)
            this.hasGit = Application.HasCommand("git");

        return this.hasGit;
    }

    /*
     * Whether the open project is inside a working tree.
     *
     * `rev-parse --is-inside-work-tree` and not "is there a `.git` directory":
     * a project in a subdirectory of a repository is in one, a worktree added
     * with `git worktree` has a `.git` *file*, and a submodule has neither
     * shape. Asking git is the only answer that is right in all three.
     */
    get isRepo() {
        if (!this.available || !this.ide.project) return false;
        if (this.repoOf === this.ide.project) return this.inRepo;

        const r = this.run(["rev-parse", "--is-inside-work-tree"]);

        this.repoOf = this.ide.project;
        this.inRepo = r.ok && r.out.trim() === "true";
        this.prefix = this.inRepo
            ? this.run(["rev-parse", "--show-prefix"]).out.trim()
            : "";
        return this.inRepo;
    }

    /*
     * --- the two ways of saying where a file is -----------------------------
     *
     * **git speaks in paths from the root of the repository and the IDE speaks
     * in paths from the root of the project**, and they are the same sentence
     * only when the project *is* the repository. A project in a subdirectory --
     * `examples/clients` of this very repository, which is how it was found --
     * has git saying `examples/clients/Main.js` where every door in the IDE
     * (`openInTab`, the tree's keys, `Path.Join(project, …)`) says `Main.js`.
     *
     * The failure is quiet and total: the tree marks nothing because no name
     * ever matches, and the diff's second pane is **empty**, because the file
     * it went looking for was `<project>/examples/clients/Main.js`. Which is
     * exactly what it looked like from outside -- the original on the left, a
     * blank editor on the right, and no changes in either.
     *
     * So `prefix` is git's own answer (`rev-parse --show-prefix`, empty at the
     * root), and everything crossing the boundary goes through one of these
     * two. Nothing else in `ide/` needs to know that the boundary exists.
     */
    strip(path) {
        /* `prefix` is git's own `rev-parse --show-prefix`, repo-relative like
         * the path it is being taken off -- `Path.Relative` is lexical and
         * does not care, and answers the path unchanged at the repo root,
         * where the prefix is "". */
        return Path.Relative(path, this.prefix || "");
    }

    full(name) { return `${this.prefix || ""}${name}`; }

    /*
     * And the other half of the same fact: a repository can hold more than this
     * project. `status` in a subdirectory lists the whole repository, so the
     * panel would offer to stage somebody else's folder and the tree would try
     * to mark a file it does not have.
     *
     * `-- .` is the pathspec that says *here and below*, relative to the `-C`
     * this class already passes. The commit itself is still git's -- what is
     * staged is what is committed, wherever it was staged from -- because
     * inventing a narrower commit would be inventing a different git.
     */
    here() { return ["--", "."]; }

    /* The project is another one, or has become a repository since. */
    forget() {
        this.repoOf = null;
        this.prefix = "";
        this.states = new Map();
        this.branchName = "";
        this.staged = this.changed = 0;
        this.distance = null;
        this.remoteNames = [];
    }

    /* --- running it --------------------------------------------------------- */

    /*
     * A question, answered now.
     *
     * `{ ok, out, said, code }` and never an exception: every caller here has
     * something to do with a failure -- a repository that is not one, a file
     * with no version in the index -- and none of them wants a traceback for it.
     *
     * **`out` is the answer and `said` is what a person reads**, both streams.
     * Git warns on stderr and goes on -- a folder it cannot open, a line ending
     * it will change -- and with the two in one the warning was parsed as the
     * first record of `status`: the files after it were gone from the panel.
     */
    run(args) {
        if (!this.available || !this.ide.project)
            return { ok: false, out: "", said: "", code: -1 };

        const r = Exec.Wait(["git", ...GIT_LITERAL, "-C", this.ide.project, ...args],
                            { Timeout: GIT_TIMEOUT, Stderr: "separate" });

        return { ok: r.ExitCode === 0, out: r.Output, code: r.ExitCode,
                 said: `${r.Output}${r.Errors || ""}`.trim() };
    }

    /*
     * Something that talks to a server, into the log pane.
     *
     * Never `Wait`: a fetch over a slow link would freeze the IDE for as long
     * as it took, with no way to stop it and nothing on screen saying why.
     * This is `Runner.start` with a different child.
     */
    remote(args, done) {
        if (this.job) return false;

        this.ide.log(`> git ${args.join(" ")}\n`);
        this.job = Exec.Run(["git", ...GIT_LITERAL, "-C", this.ide.project, ...args],
                            { Directory: this.ide.project, Environment: NO_PROMPT },
                            (line) => this.ide.log(`${line}\n`),
                            (code) => {
                                this.job = null;
                                this.ide.log(code === 0 ? "[git ok]\n"
                                                        : `[git failed: ${code}]\n`);
                                /* The worktree may be another one now. */
                                this.refresh();
                                this.ide.refresh();
                                if (done) done(code === 0);
                            });
        this.ide.refresh();
        return true;
    }

    stop() {
        if (this.job) this.job.Stop();
    }

    /* --- what it says about the project ------------------------------------- */

    /*
     * The branch, or what to say when there is not one.
     *
     * A repository with no commit yet has a branch name and no commit to point
     * it at, and a checkout of a tag or a bare commit has a commit and no
     * branch. `--abbrev-ref HEAD` answers `HEAD` for the second, which is git's
     * own word for *detached* and not a name to show.
     */
    branch() {
        const r = this.run(["rev-parse", "--abbrev-ref", "HEAD"]);
        const name = r.ok ? r.out.trim() : "";

        return name === "HEAD" || name === "" ? "" : name;
    }

    /*
     * Every changed path, as git itself spells one record: the index letter,
     * the worktree letter, and the path.
     *
     * **`--porcelain=v1 -z`, and never the human output.** The human one is
     * translated -- the IDE would read `modificado` on this machine -- and the
     * porcelain is a documented contract. `-z` is what survives a file name
     * with a space or an accent in it, which is not an edge case in a project
     * written in Spanish.
     *
     * A record is `XY<space><path>`, NUL-terminated; with `-z` a rename is
     * `R<something><NUL>new<NUL>old` -- the record's own path is the **new**
     * name and the old one arrives as a record of its own, consumed here
     * rather than read as a path with no state. Measured, not remembered:
     * `git status --porcelain=v1 -z` after a `git mv viejo nuevo` is
     * `R  nuevo.txt\0viejo.txt\0`, and the two were read the other way round.
     *
     * **This is the one reading of `status`**, and the three answers built on
     * it -- `status`'s map of one letter per file, `split`'s two lists, the
     * Changes page's tree -- are projections of it. Two parsers of one
     * porcelain is how two lists come to disagree, which is the shape of bug
     * the `-z` and the rename each were.
     *
     * Each record carries the three questions every caller asks, answered in
     * one spelling: `untracked` is the `??` row git has never been told about,
     * `staged` is a place in the index, and **`versioned` is a place in the
     * last commit** -- an added file (`A`) is not versioned until the commit
     * that puts it there, which is what the panel's branch says and why
     * ticking a new file does not move it. A rename is versioned by the index
     * letter it carries (`R` comes from a file that was in a commit), and so
     * are a modification and a deletion.
     *
     * **`-uall`**, and not the default `-unormal`: an untracked directory
     * arrives as one `dir/` row otherwise, and a row nobody can open, tick or
     * ignore is not a row. Measured: `?? forms/` versus one record per file
     * inside it. The price is a long list where a directory holds thousands of
     * files, which is what the reader asked to see.
     */
    changes() {
        const out = [];
        const r   = this.run(["status", "--porcelain=v1", "-z", "-uall",
                              ...this.here()]);

        if (!r.ok) return out;

        const parts = r.out.split("\0");

        for (let i = 0; i < parts.length; i++) {
            const record = parts[i];
            if (record.length < 4) continue;          /* "" and any tail */

            const index = record[0];
            const tree  = record[1];
            const path  = this.strip(record.slice(3));

            /* The old name, kept: unstaging a rename has to name both halves
             * (`unstage`). */
            const from = porcelainRenamed(index, tree) ? this.strip(parts[++i] || "") : "";
            if (index === "!") continue;                       /* ignored */

            out.push({ path, index, tree, from,
                       untracked: index === "?",
                       versioned: index !== "A" && index !== "?",
                       staged:    index !== " " && index !== "?" });
        }
        return out;
    }

    /*
     * The map the tree's indicators and the status bar read: one letter per
     * path, the worktree's when it has one.
     *
     * The worktree's wins because what it answers is *is there something left
     * to do here* -- a file staged and then edited again is not a file that is
     * ready.
     */
    status() {
        const out = new Map();
        let staged = 0, changed = 0;

        for (const c of this.changes()) {
            if (c.untracked) {
                out.set(c.path, UNTRACKED);
                changed++;
                continue;
            }
            out.set(c.path, c.tree !== " " ? c.tree : c.index);
            if (c.index !== " ") staged++;
            if (c.tree  !== " ") changed++;
        }

        this.staged  = staged;
        this.changed = changed;
        return out;
    }

    /* Asked again, and everything that shows it brought up to date. */
    refresh() {
        if (!this.isRepo) {
            this.forget();
            return;
        }

        this.refreshStatus();
        this.branchName  = this.branch();
        this.distance    = this.aheadBehind();
        this.remoteNames = this.remotes();
    }

    /*
     * Only what **writing a file** can change, which is one child process.
     *
     * The split is not premature: saving is the commonest thing that happens in
     * an IDE, and three of the four questions above cannot have a different
     * answer because of it -- the branch is the branch, the remotes are the
     * remotes, and how far ahead it is changes when something is committed or
     * fetched, not when a buffer is written. `refresh` is still the door for
     * everything that acts on the repository.
     */
    refreshStatus() {
        if (!this.isRepo) {
            this.forget();
            return;
        }
        this.states = this.status();
    }

    /* The letter for a path of the project, or `""`. */
    stateOf(name) {
        return this.states.get(name) || "";
    }

    /*
     * A file as some version of it has it, or null.
     *
     * `git show :<path>` is the index and `HEAD:<path>` the last commit, which
     * are the two *befores* a diff can want. Null and not `""` for a path that
     * version does not have: a file that was just added has no version in HEAD,
     * and showing it as an empty file is exactly right for a diff and exactly
     * wrong for anything that asks whether it is there.
     */
    show(where, name) {
        const r = this.run(["show", `${where}:${this.full(name)}`]);
        return r.ok ? r.out : null;
    }

    /* --- remotes ----------------------------------------------------------- */

    /* Whether there is anywhere to push to. A repository with no remote is an
     * ordinary thing -- `git init` makes one -- and the commands that need one
     * are off rather than failing when they are pressed. */
    remotes() {
        const r = this.run(["remote"]);
        return r.ok ? r.out.split("\n").filter((n) => n !== "") : [];
    }

    /*
     * How far the branch is from the one it follows, as `{ ahead, behind }`.
     *
     * `null` when the branch follows nothing, which is not a failure: a branch
     * made here and never pushed has no upstream, and answering `0, 0` would say
     * *you are in step with something* about a thing there is nothing to be in
     * step with.
     *
     * **It counts what was last fetched** and never talks to the server -- that
     * is `fetch`'s job and it is the one command here that takes as long as the
     * network does. A number that went to the network on every refresh would put
     * the status bar behind a round trip.
     */
    aheadBehind() {
        /* `@{u}` is not a string Git for Windows passes through the MSYS
         * runtime intact -- it arrives as `@u`.  The porcelain v2 branch header
         * is the same two numbers without a ref syntax to mangle, and the
         * pathspec keeps it to this project when the repository holds more. */
        const r = this.run(["status", "--porcelain=v2", "--branch", "--", "."]);
        if (!r.ok) return null;

        for (const line of r.out.split("\n")) {
            const m = new Regex(/^# branch\.ab \+(\d+) -(\d+)$/).Match(line);
            if (m) return { ahead: Number(m.Group(1)), behind: Number(m.Group(2)) };
        }
        return null;
    }

    /*
     * The three that talk to a server.
     *
     * All through `remote`, which is `Exec` into the log pane and not
     * `Exec.Wait`: these take as long as somebody else's server does, and a
     * `Wait` would freeze the IDE for that long with no way to stop it. The Stop
     * button reaches them, and reaches the whole process group -- git spawns ssh
     * and ssh is the one actually waiting.
     */
    fetch(done) { return this.remote(["fetch", "--all", "--prune"], done); }

    /*
     * Cloning, which is the one command here that runs where there is no
     * project: `run` and `remote` both pass `-C <project>` and there is not one
     * yet. It is still this class's child, because *nothing else in `ide/` runs
     * a child of its own* is what makes the worktree one file's business -- and
     * it takes `this.job`, so the Stop button reaches a clone of something big
     * exactly as it reaches a fetch.
     */
    clone(url, where, done) {
        if (this.job || !this.available) return false;

        this.ide.log(`> git clone ${url}\n`);
        this.job = Exec.Run(["git", "clone", "--", url, where],
                            { Directory: Path.Parent(where), Environment: NO_PROMPT },
                            (line) => this.ide.log(`${line}\n`),
                            (code) => {
                                this.job = null;
                                this.ide.log(code === 0 ? "[git ok]\n"
                                                        : `[git failed: ${code}]\n`);
                                this.ide.refresh();
                                if (done) done(code === 0);
                            });
        this.ide.refresh();
        return true;
    }
    pull(done)  { return this.remote(["pull", "--ff-only"], done); }

    /*
     * Pushing, and the one flag it carries.
     *
     * `--set-upstream` on a branch that follows nothing, because the alternative
     * is git refusing with an instruction to re-run the command with that flag,
     * which is a computer asking a person to retype what it already knows. On a
     * branch that has one it is absent and the push is an ordinary push -- to
     * wherever that branch already goes, which is git's business and not ours.
     *
     * **And the remote is the repository's, never a name assumed.** This used
     * to say `origin` whatever the repository called its remote, so a clone
     * whose remote was `upstream` could not push at all and a repository with
     * two pushed to the first by accident. One remote is the answer; several is
     * a question, put with `AskForm` and naming them, because which server a
     * branch belongs on is exactly the thing only the person knows. What comes
     * back is `false` when a job is already running, the dialog when it asked,
     * and `true` when the push started.
     */
    push(done) {
        if (this.job) return false;
        if (this.aheadBehind() || !this.branchName)
            return this.remote(["push"], done);

        const names = this.remotes();
        if (names.length === 0) {
            this.ide.log(Locale.Text("git: there is no remote to push to\n"));
            return false;
        }
        if (names.length === 1) return this.pushTo(names[0], done);

        return AskForm.prompt(
            Locale.Text("Push"),
            Locale.Text("The branch {0} follows nothing yet. Push it to which remote? ({1})",
                        this.branchName, names.join(", ")),
            names.includes("origin") ? "origin" : names[0],
            (answer) => {
                if (!names.includes(answer)) {
                    Message.Error("{0} is not a remote of this repository.", answer);
                    return;
                }
                this.pushTo(answer, done);
            });
    }

    pushTo(name, done) {
        return this.remote(["push", "--set-upstream", name, this.branchName], done);
    }

    /* --- changing what is about to be committed ----------------------------- */

    /*
     * Staging, unstaging, and the `--` that is not decoration.
     *
     * What these act on are **paths git itself named** -- the porcelain's own
     * output, never a string typed anywhere -- and `--` is what keeps a file
     * called `-f` a file and not a flag. They live here rather than in the
     * window that has the buttons because the side panel has the same commands,
     * and two implementations of *stage* would be two sets of guards.
     */
    stage(paths) { return this.act(["add", "--"], paths); }

    /*
     * Taking a file out of the index.
     *
     * **`restore --staged` restores from HEAD, and a repository nobody has
     * committed to yet has no HEAD to restore from**: `git restore --staged`
     * fails there with *could not resolve 'HEAD'* -- measured, in the first
     * repository the panel was used on -- and a first commit is exactly where
     * taking a file back out of the index happens. There the way out is
     * `git rm --cached`: it takes the entry out and leaves the worktree alone,
     * which is what *unstage* means when there is no version to restore to.
     *
     * `-f` because that is the only way for a file edited after the `add` --
     * git refuses otherwise, the staged copy being different from both the
     * file and a HEAD that does not exist -- and with `--cached` it throws
     * away the index entry and nothing else. `-r` because a porcelain record
     * can name a whole new folder.
     */
    unstage(paths) {
        if (!paths || !paths.length) return this.act([], paths);

        return this.hasHead()
            ? this.act(["restore", "--staged", "--"], this.withRenamed(paths))
            : this.act(["rm", "--cached", "-f", "-r", "--"], paths);
    }

    /*
     * **A staged rename is two entries of the index, and the row names one.**
     * `R  nuevo` is `nuevo` added *and* `viejo` deleted; `restore --staged --
     * nuevo` takes back only the first, and what was left was `D  viejo`
     * staged beside `?? nuevo` -- measured, after a `git mv` -- so the next
     * commit recorded a deletion nobody asked for. Unstaging the row unstages
     * the old name with it, which is what puts the index back where it was.
     *
     * Not a copy (`C`): its source is untouched in the index, and restoring
     * that would throw away edits to it that the row does not show.
     */
    withRenamed(paths) {
        const out = [...paths];
        for (const c of this.changes())
            if (c.index === "R" && c.from && paths.includes(c.path) && !out.includes(c.from))
                out.push(c.from);
        return out;
    }

    /* Whether the branch has a commit to point at. A question about a ref, and
     * `-q` keeps the repository with no commit from answering prose. */
    hasHead() {
        return this.run(["rev-parse", "--verify", "-q", "HEAD"]).ok;
    }

    act(command, paths) {
        if (!paths || !paths.length) return { ok: true, out: "", said: "", code: 0 };

        const r = this.run([...command, ...paths]);
        if (!r.ok) this.ide.log(`git: ${r.said}\n`);
        return r;
    }

    /*
     * Throwing work away, which is the one thing here with no undo.
     *
     * **An untracked file is deleted and not restored**: `git restore` has
     * nothing to restore it from, so the two halves are two different
     * operations, and the caller's question ("are you sure?") is two different
     * sentences. Asking is the caller's job -- a module does not open windows --
     * and telling them apart is `worktree` below, which is what it words it by.
     * Git is asked here and not `stateOf`: a file committed from a terminal
     * since the last refresh was still `?` there, and was deleted.
     *
     * `asked` is what `worktree` said when the question was put: a file that is
     * no longer that is left alone. Answers what went wrong, a line each.
     *
     * **An untracked folder is one row**: the porcelain says `?? d/` about a
     * directory git has never seen any file of, so `File.Delete` -- which
     * takes a file or an *empty* directory -- threw on it, after the restore
     * had already run, and the window that asked was left showing a state
     * that was no longer true. It goes to the trash like anything else the
     * IDE deletes (`FormFiles.deleteFiles`), whole, and `DeleteTree` is the
     * fallback where there is no trash. A failure is logged and the rest go
     * on; the caller refreshes either way.
     */
    discard(paths, asked) {
        const now   = this.worktree(paths);
        const same  = [...now.keys()].filter((f) => !asked || asked.get(f) === now.get(f));
        const known = same.filter((f) => !now.get(f));
        const fresh = same.filter((f) => now.get(f));
        const wrong = [];

        if (asked && same.length < asked.size)
            wrong.push(Locale.Text("Changed while the question was open, and left as it is: {0}",
                [...asked.keys()].filter((f) => !same.includes(f)).join(", ")));
        const r = this.act(["restore", "--"], known);
        if (!r.ok) wrong.push(r.said);
        for (const f of fresh) {
            const path = Path.Join(this.ide.project, new Regex(/\/$/).Replace(f, "", 1));
            if (!File.Exists(path)) continue;
            try {
                try {
                    File.Trash(path);
                } catch (e) {
                    if (File.IsDir(path)) Directory.DeleteTree(path);
                    else File.Delete(path);
                }
            } catch (e) {
                const said = Locale.Text("git: cannot delete {0}: {1}\n", f, e.message);
                this.ide.log(said);
                wrong.push(said.trim());
            }
        }
        return wrong;
    }

    /*
     * Which of these have something in the worktree to throw away: a file git
     * has never been told about, or one whose worktree differs from the index.
     * A change that is only staged has nothing to discard -- `git restore`
     * leaves it as it is -- so it is not counted in the question either.
     * A map, path to whether git has never been told about it: *deleted* and
     * not *restored*.
     */
    worktree(paths) {
        const live = new Map(this.changes().map((c) => [c.path, c]));
        const out  = new Map();
        for (const p of paths) {
            const c = live.get(p);
            if (c && (c.untracked || c.tree !== " ")) out.set(p, c.untracked);
        }
        return out;
    }

    /*
     * Throwing work away, which is the one command here with no undo: asked
     * first, by name and by count, and the one place both the window and the
     * panel ask it -- so the wording, the count and the work agree. An
     * untracked file is **deleted** and not restored, which is a different
     * sentence and is said as one.
     *
     * `after` runs once whatever went has gone, error or not: a view left
     * showing the rows it had would offer to discard them again. Answers the
     * question it put, or null when nothing chosen had anything to discard.
     */
    askDiscard(paths, after) {
        const asked = this.worktree(paths);
        const files = [...asked.keys()];
        if (!files.length) return null;

        const fresh = files.filter((f) => asked.get(f));
        return ConfirmForm.ask(
            Locale.Text("Discard changes"),
            fresh.length
                ? Locale.Plural("Throw away {0} file, and delete it if it is new?",
                                "Throw away {0} files, deleting the new ones?",
                                files.length)
                : Locale.Plural("Throw away what was written in {0} file?",
                                "Throw away what was written in {0} files?",
                                files.length),
            Locale.Text("Discard"),
            () => {
                try {
                    const wrong = this.discard(files, asked);
                    if (wrong.length) Message.Error("{0}", wrong.join("\n"));
                } finally {
                    /* The files changed underneath whatever is open: each tab
                     * is watching its own, and the reload bar is what that
                     * looks like. */
                    if (after) after();
                }
            });
    }

    /*
     * One path into the project's own `.gitignore`, making the file when there
     * is none.
     *
     * **The project's and not the repository root's**: a pattern is relative to
     * the `.gitignore` it is written in, so the entry stays inside the project
     * and a project that is a subdirectory of a bigger repository never edits a
     * file beside it. The line is `gitignoreEntry`'s, and an entry already
     * there is left alone rather than written twice.
     *
     * Answers whether the file is now ignored. A file that cannot be read or
     * written is a line in the log and `false` -- the same bargain every other
     * failure here makes: the caller refreshes and the row stays.
     */
    ignore(name) {
        const file  = Path.Join(this.ide.project, ".gitignore");
        const entry = gitignoreEntry(name);
        let   text  = "";

        if (File.Exists(file)) {
            try {
                text = File.Load(file);
            } catch (e) {
                this.ide.log(Locale.Text("git: cannot read .gitignore: {0}\n", e.message));
                return false;
            }
        }

        if (text.split("\n").includes(entry)) return true;
        if (TabSet.foreignAmong(this.ide.project, [".gitignore"])) {
            this.ide.log(Locale.Text("git: cannot write .gitignore: {0}\n", "it is not UTF-8"));
            return false;
        }

        /* A file whose last line has no newline would otherwise swallow the
         * entry into it. */
        if (text !== "" && text.slice(-1) !== "\n") text += "\n";

        try {
            File.Save(file, `${text}${entry}\n`);
        } catch (e) {
            this.ide.log(Locale.Text("git: cannot write .gitignore: {0}\n", e.message));
            return false;
        }
        return true;
    }

    /*
     * The commit.
     *
     * `-m` with the message as its **own argument**, which is already safe:
     * `Exec` takes an argv and not a command line, so nothing between here and
     * git can read a newline or a quote in it as anything. `-F -` would be the
     * answer if there were a shell in the way, and there is not.
     *
     * **A job, as `remote` is, and not a question.** A commit runs the
     * repository's hooks, and a linter or a test suite takes what it takes:
     * through `run` it was killed at `GIT_TIMEOUT`, with the window frozen
     * until then, no commit and not a word. `done({ ok, said, code })` when it
     * ends; `false` when another job is running. Stop reaches it.
     */
    commit(message, done) {
        if (this.job || !this.available || !this.ide.project) return false;

        const said = [];
        this.ide.log("> git commit\n");
        this.job = Exec.Run(["git", ...GIT_LITERAL, "-C", this.ide.project,
                             "commit", "-m", message],
                            { Directory: this.ide.project, Environment: NO_PROMPT },
                            (line) => { said.push(line); this.ide.log(`${line}\n`); },
                            (code) => {
                                this.job = null;
                                this.ide.refresh();
                                done({ ok: code === 0, said: said.join("\n").trim(), code });
                            });
        this.ide.refresh();
        return true;
    }

    /* --- branches -------------------------------------------------------- */

    /*
     * Every local branch, in git's own order.
     *
     * `for-each-ref` and not `branch`: the latter draws a `*` beside the current
     * one and indents the rest, which is a display and not a list -- and it
     * translates nothing but is still formatting meant for a person. A ref name
     * cannot contain a newline, so one per line is unambiguous here in a way it
     * is not for paths.
     */
    branches() {
        const r = this.run(["for-each-ref", "--format=%(refname:short)",
                            "refs/heads"]);

        return r.ok ? r.out.split("\n").filter((n) => n !== "") : [];
    }

    /*
     * Moving to another branch, or making one.
     *
     * `switch` and not `checkout`: they overlap, and the overlap is the problem
     * -- `git checkout <name>` moves to a branch or throws away a file's changes
     * depending on what the name turns out to be, which is the ambiguity `switch`
     * and `restore` were split out to end. A branch name that is also a path is
     * not a hypothetical in a project whose folders are called `forms` and
     * `modules`.
     */
    switchTo(name) {
        return this.run(["switch", "--", name]);
    }

    newBranch(name) {
        return this.run(["switch", "-c", name]);
    }

    /*
     * Deleting one, and never with `-D`.
     *
     * `-d` refuses a branch whose commits are on no other branch, which is git
     * saying *this would lose work*. Offering a force here would be offering to
     * ignore the one check that matters; what the IDE does with the refusal is
     * show it, and the Terminal tab is where somebody who means it goes.
     */
    deleteBranch(name) {
        return this.run(["branch", "-d", "--", name]);
    }

    /* --- the log ----------------------------------------------------------- */

    /*
     * The last commits, as records.
     *
     * `-z` between commits and `%x1f` between the fields of one: a subject can
     * contain anything a person can type, including the tabs and newlines that
     * every other separator would be. Which is the same argument `status -z`
     * makes, and it only became possible when `Exec.Wait` stopped ending its
     * answer at the first NUL.
     */
    log(count) {
        const r = this.run(["log", "-z", `--max-count=${count || 60}`,
                            "--format=%h%x1f%an%x1f%ar%x1f%s", ...this.here()]);
        if (!r.ok) return [];

        return r.out.split("\0").filter((c) => c !== "").map((record) => {
            const [sha, who, when, subject] = record.split("\x1f");
            return { sha, who, when, subject: subject || "" };
        });
    }

    /* Which files one commit touched, and what it did to each. */
    filesIn(sha) {
        const r = this.run(["show", "--name-status", "--format=", "-z", sha,
                            ...this.here()]);
        if (!r.ok) return [];

        /* `-z` here is `STATUS<NUL>path<NUL>`, and a rename is three fields. */
        const parts = r.out.split("\0").filter((p) => p !== "");
        const out   = [];

        for (let i = 0; i < parts.length; i += 2) {
            const state = parts[i][0];
            if (state === "R" || state === "C") {
                out.push({ path: this.strip(parts[i + 2]), state });
                i++;                              /* three fields, not two */
                continue;
            }
            out.push({ path: this.strip(parts[i + 1]), state });
        }
        return out;
    }

    /* One file as a commit left it, and as the commit before it had it. */
    fileAt(sha, name)     { return this.show(sha, name); }
    fileBefore(sha, name) { return this.show(`${sha}^`, name); }

    /* What one commit changed, as a diff. */
    commitDiff(sha, name) {
        const args = ["show", "--no-color", "--no-ext-diff", "--format=", sha];
        args.push("--", name || ".");

        const r = this.run(args);
        return r.ok ? r.out : "";
    }

    /*
     * The changes, split into the two questions the viewer asks.
     *
     * The porcelain's two columns are the index and the worktree, and a file can
     * be in both at once -- staged and then edited again, which is the case a
     * single letter cannot describe and the reason this reads the record rather
     * than `states`. A path appears in both lists then, which is the truth: part
     * of it is in the next commit and part of it is not.
     *
     * A rename is a record with two columns like any other: `RM` is renamed in
     * the index *and* edited again since, and reading it as staged alone hid the
     * edit -- the panel could not list, stage or discard it, while `git status`
     * shows it on both sides. The old name is consumed by `changes()` and the
     * two letters are read here.
     */
    split() {
        const out = { staged: [], unstaged: [] };

        for (const c of this.changes()) {
            if (c.untracked) {
                out.unstaged.push({ path: c.path, state: UNTRACKED });
                continue;
            }
            if (c.index !== " ") out.staged.push({ path: c.path, state: c.index });
            if (c.tree  !== " ") out.unstaged.push({ path: c.path, state: c.tree });
        }
        return out;
    }

    /*
     * What git itself says the difference is, as a unified diff.
     *
     * The half the side-by-side panes cannot do: a rename, a binary, a file too
     * big to read line against line. `--no-color` because the IDE is not a
     * terminal and the escape codes would land in the buffer as text, and
     * `--no-ext-diff` because a configured external differ is somebody's
     * graphical tool and would open a window of its own from inside the IDE.
     */
    diff(name, staged) {
        const args = ["diff", "--no-color", "--no-ext-diff"];

        if (staged) args.push("--cached");
        args.push("--", name);

        const r = this.run(args);
        return r.ok ? r.out : "";
    }

    /*
     * The tree's rows, with what git says about each stuck on the end.
     *
     * `name [M]` through `SetText`, and the label the tree remembers put back
     * first -- a decoration applied to its own decoration is how `name [M] [M]`
     * happens on the second refresh.
     *
     * **A group node stands for a form's two files**, and either of them being
     * changed changes the form: `byKey` says which file a key is for, so the
     * key whose file has a state is the key that gets the mark, whichever half
     * of the pair it is. Which is also why this walks `byKey` and not the
     * states: one is the tree's answer and the other is git's, and the tree is
     * the one being drawn.
     */
    markTree() {
        const tree   = this.ide.projectTree;
        const labels = tree.labels || {};

        if (!this.available || !this.isRepo) return;

        for (const key of Dictionary.Keys(labels)) {
            const file  = tree.byKey[key];
            const state = file ? this.stateOf(file) : "";
            const shown = state ? `${labels[key]} [${state}]` : labels[key];

            this.ide.FileTree.SetText(key, shown);
        }
    }

    /* What the status bar says about the repository, or `""`. */
    summary() {
        if (!this.isRepo) return "";

        const bits = [];
        if (this.branchName) bits.push(this.branchName);
        else                 bits.push(Locale.Text("detached"));

        if (this.staged)  bits.push(Locale.Text("{0} staged", this.staged));
        if (this.changed) bits.push(Locale.Text("{0} changed", this.changed));

        /*
         * And how far from what it follows, in git's own arrows -- which mean
         * the same thing in every tool that draws them, so there is nothing to
         * learn. Absent when the branch follows nothing, which is a state and
         * not a zero.
         */
        if (this.distance) {
            if (this.distance.ahead)  bits.push(`\u2191${this.distance.ahead}`);
            if (this.distance.behind) bits.push(`\u2193${this.distance.behind}`);
        }

        return bits.join("  ");
    }
}
