/*
 * Where a name is used, and moving it everywhere it means the same thing.
 *
 * F12 answers *where is this declared*; this answers the other half of the
 * same question -- **where else is it** -- which is the one a rename needs and
 * the one a person asks before touching a name at all. `Navigator`'s
 * doctrine holds here word for word: table lookups and the parser's answers,
 * never inference, and a refusal said out loud where an answer would be a
 * guess.
 *
 * **A reference is a word in code, and `Lex` is what says which words are
 * code.** A mention in a comment or in a string is not a reference, and a
 * rename that moved one would be renaming prose -- which is why the scanner
 * exists and why this module is small.
 *
 * **What the rename refuses is the design, not a gap.** A JavaScript file with
 * no resolver cannot tell `this.greet` from `other.greet`, and a rename that
 * rewrote every `greet` would be right until the day two objects shared a name
 * -- and the failure is a program that still runs and does the wrong thing,
 * which is the one outcome worse than refusing. So the shapes are enumerated,
 * anything else is a refusal that names the file and the line, and what can be
 * renamed is what the project *declares*: a class, a top-level function or a
 * method.
 *
 * Controls are deliberately not here. A control's name is the `.form`'s and
 * its handlers follow it -- `Designer.renameControl` already carries both, and
 * a second implementation of that is the second answer this tree keeps
 * refusing to write.
 */
"use strict";

/* What a name can be: the parser's own rule for an identifier, and nothing
 * else. Both sides of a rename go through it, because `to` becomes the text of
 * a file. */
const REFACTOR_WORD = new Regex(/^[A-Za-z_$][\w$]*$/);

/* The kinds `Source.Symbols` reports that name something a rename can
 * move. `Variable` is not one: a local belongs to a scope this cannot see. A
 * `Static` is not either: it is reached as a member of its class, and the
 * receiver of `Class.Make` is not something this can attribute -- the same
 * shape a method rename refuses, one level up. */
const REFACTOR_DECLS = ["Class", "Function", "Method", "Getter", "Setter",
                        "Static", "StaticGetter", "StaticSetter", "Field"];

/* And the ones that are members of their class rather than of an instance:
 * found as declarations, so the refusal can name what it is, and never
 * rewritten -- `Class.Make` is a member access whose receiver is not something
 * this can attribute. */
const REFACTOR_STATICS = ["Static", "StaticGetter", "StaticSetter"];

/* And of those, the ones that are reached through `this.` -- a method, and the
 * two halves of a property declared with `get`/`set`, which are one name and
 * two declarations. */
const REFACTOR_MEMBERS = ["Method", "Getter", "Setter"];

export class Refactor {

    /** @param {MainForm} ide */
    constructor(ide) {
        this.ide = ide;
    }

    /* --- reading ------------------------------------------------------------ */

    /*
     * What a `.js` says **now**: the open tab's editor, or the file. `null`
     * for a name that cannot be read at all.
     *
     * The tab first, and for the reason every reader in this IDE does it: a
     * name written a moment ago and not saved is still a name, and a rename
     * that missed it would leave the file and the screen disagreeing.
     */
    sourceOf(name) {
        const state = this.ide.openTabs.get(name);
        if (state && state.editor) return state.editor.Text;

        try {
            return File.Load(Path.Join(this.ide.project, name));
        } catch (e) {
            return null;              /* gone, or not text this IDE may rewrite */
        }
    }

    /*
     * The project's own `.js`, the ones `sources` names and the loose ones
     * alike -- and **not the libraries it uses**: a library is code the project
     * keeps for other projects too, and a rename that reached into one would
     * edit it behind every one of them. `Classes.inLibrary` is the same
     * question the tree asks to file a component under its library tab, so the
     * two cannot disagree about what a library is.
     */
    jsFiles() {
        return this.ide.classes.files.filter(
            (f) => Path.IsExtension(f, "js") &&
                   this.ide.classes.isActiveSource(f) &&
                   !this.ide.classes.inLibrary(f));
    }

    /*
     * A whole word, and `$` is why this is not `\b`.
     *
     * The engine's boundary treats `$` as a non-word character, so `\bgreet\b`
     * matches inside `$greet` -- and this language's identifiers may hold a
     * `$`, which makes that a name of its own. The guards are spelled out, and
     * the left one is captured because a match at the start of a line has no
     * character in front of it.
     */
    wordPattern(word) {
        return new Regex(
            `(^|[^A-Za-z0-9_$])${Regex.Escape(word)}(?![A-Za-z0-9_$])`,
            { Multiline: true });
    }

    /*
     * Every occurrence of the word in one file's *code*, each with the line and
     * the text of the line it is on.
     *
     * `Lex.blank` is what makes a comment and a string a space: the answer
     * has the file's own length and line breaks, so the offset found in it is
     * the offset in the original and nothing has to be translated.
     */
    occurrences(name, word) {
        const source = this.sourceOf(name);
        if (source === null) return [];

        const code = Lex.blank(source);
        const out  = [];

        for (const m of this.wordPattern(word).Matches(code)) {
            const at   = m.Index + m.Value.indexOf(word);
            const line = Text.LineOf(source, at);
            out.push({ File: name, Line: line, At: at,
                       Text: (source.split("\n")[line - 1] || "").trim() });
        }
        return out;
    }

    /*
     * The binding a use at `at` resolves to, or `null` when it is not a local
     * or a parameter.
     *
     * **The parser's `Scope` is the whole of the model**: every function with
     * its line span and its parameter list, and every `Variable` at its line.
     * A variable belongs to the innermost scope that contains its line (or to
     * the file, when no function does), and a use resolves to the innermost
     * scope around it that declares the name -- walking outward, so a nested
     * function that declares its own `sum` wins over the outer one.
     *
     * Block scopes are not reported by the parser, so a `let` inside an `if`
     * is attributed to its function. That is the conservative direction for a
     * rename: it may move a use outside the block, never one inside another
     * binding's.
     */
    bindingAt(source, word, at, symbols) {
        const line = Text.LineOf(source, at);
        const syms = symbols || Source.Symbols(source);
        const scopes = syms.filter((s) => s.Kind === "Scope" && s.End > 0)
                           .sort((a, b) => a.Line - b.Line);
        const early  = this.beforeScope(source, word);

        const within = (scope, l) => l >= scope.Line && l <= scope.End;
        const inner  = (l) => {
            let found = null;
            for (const scope of scopes)
                if (within(scope, l) && !(scope.Line === l && early(l)) &&
                    (!found || scope.Line > found.Line))
                    found = scope;
            return found;
        };
        const params = (scope) =>
            new Regex(/[^A-Za-z0-9_$]+/).Split((scope.Params || "")).includes(word);

        const variableOf = (scope) => syms.find((s) =>
            s.Kind === "Variable" && s.Name === word && within(scope, s.Line) &&
            inner(s.Line) === scope);

        /* Innermost first: the first scope around the use that declares the
         * name is the binding the use means. */
        const around = scopes.filter((s) => within(s, line))
                             .sort((a, b) => b.Line - a.Line);
        for (const scope of around) {
            const param    = params(scope);
            const variable = variableOf(scope);
            if (param || variable)
                return { kind: param ? "param" : "var",
                         scope: scope.Line, name: word };
        }

        /* No function around it: a top-level `let`/`const`/`var` is the
         * file's binding, and nothing else in the file may move with it. */
        const top = syms.find((s) => s.Kind === "Variable" && s.Name === word &&
                                     !inner(s.Line));
        if (top)
            return { kind: "var", scope: 0, name: word };

        return null;
    }

    /*
     * Whether, on a line where a function starts, the word stands before it:
     * `const size = list.map((x) => ...)` declares `size` outside the arrow and
     * on its line, and lines are all the parser reports. `=>` or `) {` in front
     * of the word is a function already open. A wrong answer here is caught by
     * `proven` and `keepsTop`.
     */
    beforeScope(source, word) {
        const lines = Lex.blank(source).split("\n");
        const spot  = this.wordPattern(word);

        return (line) => {
            const code  = lines[line - 1] || "";
            const found = spot.Match(code);
            return !!found &&
                   !new Regex(/=>|\)\s*\{/).IsMatch(code.slice(0, found.Index + 1));
        };
    }

    /*
     * Rename one binding and only its uses, or refuse.
     *
     * **The compiler decides, and nothing here guesses.** The first version took
     * every word of the function that was not in a string: `this.name` and
     * `{ name: 1 }` were renamed with the local, `{ size }` lost its key, a use
     * on the line of an arrow with the same parameter was missed, and a new name
     * the function already used was captured. Each was a program that still ran.
     *
     * So three steps. `roleOf` asks what each occurrence *is*; the occurrences of
     * the function are split between this binding and the functions inside it that
     * declare the name again; and `proven` compiles the result and compares what
     * it leaves undeclared. A split that was wrong leaves a use with no
     * declaration, which is a refusal and not an edit.
     *
     * One file is all a local can live in. A file's own top-level name is a local
     * of the file only when nothing else can reach it, which is asked as well.
     */
    renameLocal(file, source, word, to, binding, symbols) {
        if (Source.Check(source))
            return { Refused: `${file} does not compile, so this cannot tell what ${word} means in it.` };

        const last   = source.split("\n").length;
        const early  = this.beforeScope(source, word);
        const own    = binding.scope
            ? symbols.find((s) => s.Kind === "Scope" && s.Line === binding.scope &&
                                  this.scopeDeclares(symbols, s, word, early))
            : { Line: 1, End: last };
        const module = symbols.some((s) => s.Kind === "Export" || s.Kind === "Import");

        if (!own)
            return { Refused: `This cannot tell which function ${word} belongs to.` };
        if (!binding.scope) {
            if (symbols.some((s) => s.Kind === "Export" && !s.From && s.Parent === word))
                return { Refused: `${word} is exported by ${file}, so other files may use it.` };
            const reader = module ? null : this.jsFiles().find((f) => f !== file &&
                this.occurrences(f, word).length);
            if (reader)
                return { Refused: `${word} is a name of the whole program, and ${reader} mentions it.` };
        }

        const within = (row, s) => row.Line >= s.Line && row.Line <= s.End;
        const inner  = symbols.filter((s) => s.Kind === "Scope" && s !== own &&
            s.Line >= own.Line && s.End <= own.End && s.End > 0 &&
            this.scopeDeclares(symbols, s, word, early));

        /* Two bindings of one function -- two loops with the same variable, two
         * arrows on one line -- cannot be told apart by line. */
        const twins = inner.some((s) => s.Line === own.Line) ||
            symbols.filter((s) => s.Kind === "Variable" && s.Name === word &&
                within(s, own) && !inner.some((i) => within(s, i) &&
                    !(i.Line === s.Line && early(s.Line)))).length +
            (this.paramsHave(own, word) ? 1 : 0) > 1;
        if (twins)
            return { Refused: `${word} is declared more than once in this function -- this rename cannot tell which one a use means.` };

        const code = Lex.blank(source);
        const rows = this.occurrences(file, word)
            .map((row) => ({ At: row.At, Line: row.Line,
                             Role: this.roleOf(source, code, row.At, word) }))
            .filter((row) => row.Role !== "name");

        for (const row of rows)
            row.Of = !within(row, own) ? "outside"
                   : inner.some((s) => within(row, s)) ? "inner" : "own";

        const taken = this.occurrences(file, to).find((row) => within(row, own) &&
            this.roleOf(source, code, row.At, to) !== "name");
        if (taken)
            return { Refused: `${to} already means something at ${file}:${taken.Line}.` };

        const mine = rows.filter((row) => row.Of === "own");
        if (!mine.length)
            return { Refused: `Nothing in this scope uses ${word}.` };
        if (!this.proven(source, word, rows, !binding.scope && !module))
            return { Refused: `This rename cannot tell every use of ${word} from another ${word} in ${file}.` };

        const text = this.replaceRows(source, word, mine.map((row) => ({ ...row, To: to })));
        if (Source.Check(text))
            return { Refused: `${file} would not compile with ${to} in place of ${word}.` };
        if (binding.scope && !this.keepsTop(source, text, word))
            return { Refused: `${word} is a name of the whole file and not of one function.` };

        const foreign = this.foreign([file]);
        if (foreign) return foreign;

        /* `rewriteSource` offers the file on disk as well, and with unsaved edits
         * that is another text, where these offsets mean nothing: see
         * `replaceRows`. */
        this.ide.tabs.rewriteSource(file, (now) => (now === source ? text : now));

        /* `const main = () => ...` at the top of a file: a module keeps it to
         * itself, and what `main` names is the program's. */
        const entry = !binding.scope && !module && this.ide.renameEntry(word, to);
        return { Moved: mine.length, Files: entry ? [file, "project.btp"] : [file] };
    }

    /*
     * What an occurrence is: `use` (a variable, declared, read or written),
     * `short` (one that is a key too, `{ size }`) or `name` -- a member, a key, a
     * method, a field -- which no variable has anything to do with.
     *
     * A brace is an object, a pattern, a block or a class, and a colon a key, a
     * ternary, a `case` or a label. Telling them apart takes a parser, and there
     * is one: a spelling only one of them accepts is put in place of the word,
     * and the compiler says whether it is that one.
     */
    roleOf(source, code, at, word) {
        const before = code.slice(0, at).trimEnd();
        const after  = code.slice(at + word.length).trimStart();
        const prev   = before.slice(-1);
        const next   = after.slice(0, 1);
        const k0     = this.fresh(source, "k0");
        const takes  = (text) => !Source.Check(
            source.slice(0, at) + text + source.slice(at + word.length));

        if (prev === "#" || (prev === "." && !before.endsWith("...")))
            return "name";

        /* `import { a as b }`, `export { a as b }`: names other files know. One
         * of this file that is exported was refused before this is asked. */
        if (new Regex(/\b(import|export)\s*(optional\s*|[\w$]+\s*,\s*)?\{[^{}]*$/).IsMatch(before))
            return "name";

        /* Only a key may be a string with a colon and another key after it. */
        if (next === ":")
            return prev !== "?" && (takes(`"k": 0, ${word}`) || takes(`"k": ${k0}, ${word}`)) ? "name" : "use";

        if ((prev === "{" || prev === ",") && ",}=".includes(next) && takes(`"k": ${k0}`))
            return "short";

        /* And only a class or an object may have a method in front of it. */
        const first = !code.slice(code.lastIndexOf("\n", at - 1) + 1, at).trim();
        if (first || "{};,*".includes(prev) ||
            new Regex(/\b(static|get|set)$/).IsMatch(before))
            if (takes(`"k"() {} ${word}`) || takes(`"k"() {}, ${word}`))
                return "name";

        return "use";
    }

    /*
     * Whether the split of `rows` is the compiler's.
     *
     * The three groups are given three names nothing uses -- this binding's, the
     * ones of the functions that declare it again, and the rest of the file's --
     * and the names left with no declaration have to be the ones there were. A
     * use put in the wrong group is then a use of a name its group does not
     * declare **where it stands**, whatever else in the file is called the same.
     */
    proven(source, word, rows, global) {
        const names = { own: this.fresh(source, "own$"), inner: this.fresh(source, "inner$"),
                        outside: this.fresh(source, "outside$") };

        const text = this.replaceRows(source, word,
            rows.map((row) => ({ ...row, To: names[row.Of] })));
        const base = this.plainTypeof(source, [word]);
        const done = this.plainTypeof(text, [names.own, names.inner, names.outside]);
        if (Source.Check(base) || Source.Check(done)) return false;

        const list = (t, back) => Source.FreeNames(t).map(
            (f) => `${f.Line} ${back.includes(f.Name) ? word : f.Name}`).join("\n");

        /* What was free outside stays free; a script's top level is always listed. */
        return list(base, []) ===
               list(done, global ? [names.own, names.outside] : [names.outside]);
    }

    /*
     * Whether the file still declares the word at its top level if it did: a
     * second `let` of it does not compile. An exported name taken for a local
     * leaves nothing undeclared in its own file, and every other one broken.
     */
    keepsTop(before, after, word) {
        const declares = (text) => !!Source.Check(`${text}\n;let ${word};`);
        return !declares(before) || declares(after);
    }

    /* `typeof x` is not a free name to the compiler, so the check reads `x`. */
    plainTypeof(text, names) {
        return new Regex(`\\btypeof(?=[\\s(]+(${names.map((n) => Regex.Escape(n)).join("|")})(?![\\w$]))`)
            .Replace(text, "      ");
    }

    /* A name the text does not hold anywhere. */
    fresh(source, base) {
        let name = base;
        while (source.includes(name)) name += "_";
        return name;
    }

    paramsHave(scope, word) {
        return new Regex(/[^A-Za-z0-9_$]+/).Split(scope.Params || "").includes(word);
    }

    /* Whether this function, and not one inside it, declares the name. */
    scopeDeclares(symbols, scope, word, early) {
        if (this.paramsHave(scope, word)) return true;
        return symbols.some((v) => v.Kind === "Variable" && v.Name === word &&
            v.Line >= scope.Line && v.Line <= scope.End &&
            !(v.Line === scope.Line && early(v.Line)) &&
            !symbols.some((s) => s.Kind === "Scope" && s !== scope && s.End > 0 &&
                s.Line > scope.Line && s.End <= scope.End &&
                v.Line >= s.Line && v.Line <= s.End &&
                !(v.Line === s.Line && early(v.Line))));
    }

    /*
     * The occurrences at these offsets, and only these, replaced by each one's
     * `To`. A `short` one keeps its key: `{ size }` is `{ size: len }`.
     *
     * **The offsets belong to one text**, the one `sourceOf` answered: the
     * editor's while the file is open. `rewriteSource` applies a change to the
     * file on disk as well, and with unsaved edits that is another text -- the
     * same offsets wrote the new name over whatever sat there. So the callers
     * leave a text that is not theirs alone: the rename is then one more unsaved
     * edit of that tab, and the file on disk still agrees with itself.
     */
    replaceRows(source, word, rows) {
        let out = "", at = 0;

        for (const row of rows.slice().sort((a, b) => a.At - b.At)) {
            if (row.At < at) continue;
            out += source.slice(at, row.At) +
                   (row.Role === "short" ? `${word}: ${row.To}` : row.To);
            at   = row.At + word.length;
        }
        return out + source.slice(at);
    }

    /*
     * The declaration the caret means. A line that declares the name answers
     * first; a `this.name` use answers with the field of the class the method
     * belongs to; anything else falls back to the first declaration, which is
     * the project-wide rule the other kinds have always used.
     */
    declarationAt(rows, word, where) {
        if (where && where.file && where.at !== undefined) {
            const source = this.sourceOf(where.file);
            if (source !== null) {
                const line = Text.LineOf(source, where.at);
                const here = rows.find((r) => r.Decl && r.File === where.file &&
                                               r.Line === line);
                if (here) return here;

                if (this.shapeAt(source, where.at, word) === "this") {
                    const syms  = Source.Symbols(source);
                    const owner = this.classOfUse(source, line, syms);

                    /* `this.name` in a static method is the class's own field,
                     * which this parser does not report; the refusal is the
                     * existing static one. */
                    if (owner && !owner.instance)
                        return { Decl: "Static", File: where.file, Line: line,
                                 Parent: owner.parent };

                    if (owner) {
                        const field = rows.find((r) => r.Decl === "Field" &&
                            r.File === where.file &&
                            (r.Parent === owner.parent ||
                             this.isSubclass(syms, owner.parent, r.Parent)));
                        if (field) return field;
                        return { Decl: "FieldMissing", File: where.file,
                                 Line: line, Parent: owner.parent };
                    }

                    /* A nested function or a field initializer: the field is
                     * in this file, and `renameField` refuses the use. */
                    const field = rows.find((r) => r.Decl === "Field" &&
                                                   r.File === where.file);
                    if (field) return field;
                    return { Decl: "FieldMissing", File: where.file,
                             Line: line, Parent: "" };
                }
            }
        }

        if (where && where.file) {
            const same = rows.find((r) => r.Decl && r.File === where.file);
            if (same) return same;
        }
        return rows.find((r) => r.Decl) || null;
    }

    /*
     * The class a `this.name` use belongs to, or `null` when it is not directly
     * in a method.
     *
     * The innermost `Scope` is the method only when the use is in its body; an
     * arrow or a nested function is a scope of its own with no `Method` at its
     * line, and `this` there is not necessarily the class. Those are refused
     * rather than guessed. A static method is the class's `this`, not the
     * instance's, and is marked so a field rename can leave it alone.
     */
    classOfUse(source, line, symbols) {
        const syms   = symbols || Source.Symbols(source);
        const scopes = syms.filter((s) => s.Kind === "Scope" &&
                                          s.Line <= line && s.End >= line)
                           .sort((a, b) => b.Line - a.Line);
        const scope  = scopes[0];
        if (!scope) return null;

        const member = syms.find((s) => s.Line === scope.Line &&
            (s.Kind === "Method" || s.Kind === "Getter" || s.Kind === "Setter" ||
             s.Kind === "Static" || s.Kind === "StaticGetter" ||
             s.Kind === "StaticSetter"));
        if (!member) return null;

        return { parent: member.Parent || "",
                 instance: REFACTOR_MEMBERS.includes(member.Kind) };
    }

    /* Whether `child` is `parent` or extends it, by the parser's `Super` chain.
     * A heritage that is an expression has no name and ends the walk. */
    isSubclass(symbols, child, parent) {
        for (let at = child, guard = 0; at && guard < 32; guard++) {
            if (at === parent) return true;
            const cls = symbols.find((s) => s.Kind === "Class" && s.Name === at);
            at = cls ? (cls.Super || "") : "";
        }
        return false;
    }

    /*
     * A class field: the declaration and the `this.name` uses of its class.
     *
     * A bare `name` is a local or a global and not the field, and `other.name`
     * is another object's; both are left exactly as they were. A `this.name` in
     * another class is another field, and one in a static method is the class's
     * own -- neither moves. A `this.name` that cannot be attributed (a nested
     * function, a field initializer) is a refusal, because a missed use is a
     * wrong rename that still runs.
     */
    renameField(word, to, decl, rows) {
        if (!decl.Parent)
            return { Refused: `${word} is a field of an anonymous class -- this cannot name the class a use belongs to.` };

        const source = this.sourceOf(decl.File);
        if (source === null)
            return { Refused: `${decl.File} cannot be read.` };

        const syms = Source.Symbols(source);
        const taken = syms.find((s) => s.Name === to && s.Parent === decl.Parent &&
            (s.Kind === "Field" || REFACTOR_DECLS.includes(s.Kind)));
        if (taken)
            return { Refused: `${to} is already a member of ${decl.Parent}.` };

        const selected = [];
        for (const row of rows) {
            if (row.File !== decl.File) continue;

            if (row.Decl) {
                if (row.Decl === "Field" && row.Line === decl.Line)
                    selected.push(row);
                continue;
            }

            if (this.shapeAt(source, row.At, word) !== "this") continue;

            const owner = this.classOfUse(source, row.Line, syms);
            if (!owner)
                return { Refused: `this.${word} at ${row.File}:${row.Line} is not directly in a method -- this cannot tell what it means.` };
            if (!owner.instance) continue;

            if (owner.parent === decl.Parent) {
                selected.push(row);
            } else if (this.isSubclass(syms, owner.parent, decl.Parent)) {
                /* The inherited field, unless the subclass declares one of its
                 * own -- then `this.word` there is that other field. */
                const own = syms.some((s) => s.Kind === "Field" &&
                                             s.Parent === owner.parent &&
                                             s.Name === word);
                if (!own)
                    return { Refused: `this.${word} at ${row.File}:${row.Line} uses ${decl.Parent}'s field from ${owner.parent} -- this cannot rename an inherited use safely.` };
            }
        }

        if (!selected.some((r) => r.Decl))
            return { Refused: `Nothing in ${decl.Parent} declares ${word}.` };

        const foreign = this.foreign([decl.File]);
        if (foreign) return foreign;

        /* Only the text the offsets are of: see `replaceRows`. */
        const text = this.replaceRows(source, word, selected.map((row) => ({ ...row, To: to })));
        this.ide.tabs.rewriteSource(decl.File, (now) => (now === source ? text : now));
        return { Moved: selected.length, Files: [decl.File] };
    }

    /*
     * The line each declaration of the word sits on, by kind and by the class
     * it is in, for one file. Only asked of a file that already holds an
     * occurrence.
     *
     * The class is `Parent`, which is what tells a method and its get/set pair
     * apart from a same-named method of another class -- the question the
     * rename has to answer before it may touch `this.` anywhere.
     */
    declarationsIn(name, word) {
        const source = this.sourceOf(name);
        if (source === null) return new Map();

        const out = new Map();
        for (const s of Source.Symbols(source))
            if (s.Name === word && REFACTOR_DECLS.includes(s.Kind))
                out.set(s.Line, { kind: s.Kind, parent: s.Parent || "" });

        return out;
    }

    /*
     * What a `.form` says under that name, as rows: a node's own name -- the
     * declaration of a control -- and a node's `type`, which is a class placed
     * as a control and therefore a use of that class.
     *
     * `Names.tableOf` is the one walk over the three blocks a form names
     * things in, so a menu item and a command are here too.
     */
    formDeclarations(word) {
        const out = [];

        for (const file of this.ide.classes.files) {
            if (!Path.IsExtension(file, "form") ||
                this.ide.classes.inLibrary(file))
                continue;

            let root;
            try { root = File.LoadJson(Path.Join(this.ide.project, file)); }
            catch (e) { continue; }

            for (const node of this.ide.names.tableOf(root)) {
                if (node.name === word)
                    out.push({ File: file, Line: 0, At: -1, Decl: "Control",
                               Text: `${node.type} ${node.name}` });
                else if (node.type === word)
                    out.push({ File: file, Line: 0, At: -1, Type: node.type,
                               Text: `placed as ${node.name}` });
            }
        }
        return out;
    }



    /*
     * Every reference to the word, in the project, **the declarations first**.
     *
     * A row is `{ File, Line, Text, Decl }`, and `Decl` is the kind when the
     * line declares the name -- `Class`, `Function`, `Method` or `Control` --
     * and absent when it only uses it. Declarations first and then the file
     * and the line, because that is the order a person reads a list of places
     * in: what it is, then where it is used.
     */
    references(word) {
        const rows = this.formDeclarations(word);

        for (const name of this.jsFiles()) {
            const found = this.occurrences(name, word);
            if (!found.length) continue;

            const decl = this.declarationsIn(name, word);
            for (const row of found) {
                const at = decl.get(row.Line);
                if (at) { row.Decl = at.kind; row.Parent = at.parent; }
            }
            rows.push(...found);
        }

        return rows.sort((a, b) => {
            if (!!a.Decl !== !!b.Decl) return a.Decl ? -1 : 1;
            const byFile = Locale.Compare(a.File, b.File);
            return byFile !== 0 ? byFile : a.Line - b.Line;
        });
    }

    /* --- writing ------------------------------------------------------------ */

    /*
     * The word replaced by `to` in one text, counted. The blanked copy decides
     * *where*, and the original is what is written back -- the spaces the
     * scanner left are not the file's.
     */
    replaceIn(source, word, to) {
        const code = Lex.blank(source);
        let out = "", at = 0, moved = 0;

        for (const m of this.wordPattern(word).Matches(code)) {
            const i = m.Index + m.Value.indexOf(word);
            out += source.slice(at, i) + to;
            at   = i + word.length;
            moved++;
        }
        return { text: out + source.slice(at), moved };
    }

    /*
     * One text with its form's class renamed: `{ Text, Left }`, or `{ Refused }`
     * with `"broken"`, `"taken"` or `"unclear"`.
     *
     * The class and its uses, and `Ns.Word` where the class is in a namespace. A
     * member, a key, a string and a comment that say the word are not the class --
     * a form is often called what its table is -- so they stay, and `Left` is the
     * lines of the last two, for a person to read.
     */
    classIn(source, word, to, ns) {
        if (Source.Check(source)) return { Refused: "broken" };

        const code  = Lex.blank(source);
        const spots = (text, name) => this.wordPattern(name).Matches(text)
                                          .map((m) => m.Index + m.Value.indexOf(name));
        const role  = (at, name) => this.roleOf(source, code, at, name);
        const under = ns ? new Regex(`(^|[^\\w$.])${Regex.Escape(ns)}\\s*\\.\\s*$`) : null;

        if (spots(code, to).some((at) => role(at, to) !== "name"))
            return { Refused: "taken" };

        const named = spots(code, word);
        const rows  = named.map((At) => ({ At, Of: "own",
                Role: under && under.IsMatch(code.slice(0, At)) ? "qualified" : role(At, word) }))
            .filter((row) => row.Role !== "name");
        if (!this.proven(source, word, rows, true)) return { Refused: "unclear" };

        const left = spots(source, word).filter((at) => !named.includes(at))
                                        .map((at) => Text.LineOf(source, at));
        return { Text: this.replaceRows(source, word, rows.map((row) => ({ ...row, To: to }))),
                 Left: Array.from(new Set(left)) };
    }

    /* The refusal for a file among these the IDE cannot write, or `null`. */
    foreign(names) {
        const name = TabSet.foreignAmong(this.ide.project, names);
        return name ? { Refused: `${name} is not UTF-8, so the IDE cannot write it and nothing was renamed. Convert the file first.` }
                    : null;
    }

    /*
     * Rename `word` to `to` across the project, or refuse and say why.
     *
     * Answers `{ Moved, Files }` when it wrote, and `{ Refused }` with a
     * sentence when it did not -- a rename is a rewrite of somebody's source
     * and a silent half of one is the failure this whole module is arranged
     * against. Nothing is written before every refusal has been checked.
     */
    rename(word, to, where) {
        if (!REFACTOR_WORD.IsMatch(word || ""))
            return { Refused: "Put the cursor on a name first." };
        if (!REFACTOR_WORD.IsMatch(to || ""))
            return { Refused: `"${to}" is not a name -- letters, digits, _ and $, and not starting with a digit.` };
        if (word === to)
            return { Refused: "The new name is the same as the old one." };

        /* A local, a parameter or a file-level `let` is a binding a scope can
         * name; the caret says which one, and the rename moves only the uses
         * that resolve to it. Without a position the old project-wide answer is
         * the only one there is, and a local is still refused there. */
        if (where && where.file && where.at !== undefined) {
            const source = this.sourceOf(where.file);
            if (source !== null) {
                try {
                    const symbols = Source.Symbols(source);
                    const binding = this.bindingAt(source, word, where.at, symbols);
                    if (binding)
                        return this.renameLocal(where.file, source, word, to,
                                                binding, symbols);
                } catch (e) {
                    /* A file that does not parse is not a binding to move;
                     * the project-wide answer below will refuse by name. */
                }
            }
        }

        let   rows = this.references(word);
        const decl = this.declarationAt(rows, word, where);

        if (!decl)
            return { Refused: `Nothing in this project declares ${word} -- only a class, a function or a method can be renamed.` };
        if (decl.Decl === "Control")
            return { Refused: `${word} is a control: rename it from the designer, which carries its handlers along.` };
        if (REFACTOR_STATICS.includes(decl.Decl))
            return { Refused: `${word} is a static of ${decl.Parent || "a class"} -- this cannot tell which class a member access belongs to.` };
        if (decl.Decl === "FieldMissing")
            return { Refused: `${word} does not name a field of ${decl.Parent || "that class"}.` };
        if (decl.Decl === "Field")
            return this.renameField(word, to, decl, rows);
        if (decl.Decl === "Class" && this.ide.classes.formOf(decl.File))
            return { Refused: `${word} is a form -- F2 renames it, and moves its .form, its tab and project.btp with it.` };

        /*
         * Modules (docs/plans/modules-plan.md): a file with `export` keeps what
         * it does not export, so the same top-level name may be declared by two
         * files and mean two things. One declared by more than one file is
         * refused -- a use elsewhere cannot be told apart -- and one a module
         * declares and does not export is that file's alone, so only that file
         * moves. An exported name moves everywhere, `import { X }` and
         * `export { X as Y }` included, since there it is code like any use.
         */
        if (decl.Decl === "Class" || decl.Decl === "Function") {
            const homes = new Set(rows.filter((r) => r.Decl === "Class" ||
                                                     r.Decl === "Function")
                                      .map((r) => r.File));
            if (homes.size > 1)
                return { Refused: `${word} is declared in ${homes.size} files -- this rename cannot tell which one a use means.` };
            if (this.privateTo(decl.File, word))
                rows = rows.filter((r) => r.File === decl.File);
        }

        /* A class a form places as a control is a use in a `.form`, and the
         * forms are rewritten rather than reported: they are JSON the IDE owns
         * the shape of, and `retypeForms` is the same road F2 already takes. */
        const placed = rows.find((r) => !r.Decl && r.At < 0 &&
                                        r.Text.startsWith("placed as"));

        /* What is already called that. A declaration anywhere, or a control --
         * either one makes the new name mean two things. */
        const taken = this.references(to).find((r) => r.Decl);
        if (taken)
            return { Refused: `${to} is already declared in ${taken.File}${taken.Line ? `:${taken.Line}` : ""}.` };

        /* And the libraries, whose top-level names share the program's one
         * scope: a class of the project renamed onto one of theirs is a
         * redeclaration, and the program does not start. They are read and not
         * rewritten, which is exactly why this has to ask. */
        if (this.libraryDeclares(to))
            return { Refused: `${to} is a class of a library this project uses -- the two would collide at load.` };

        const isMethod = REFACTOR_MEMBERS.includes(decl.Decl);

        /* A member declared in two classes is two members that share a name,
         * and `this.greet` in a third file would not say which one it means.
         * Counted by class and not by row, because a property declared with
         * `get` and `set` is one name and two declarations. */
        if (isMethod) {
            const classes = new Set(
                rows.filter((r) => REFACTOR_MEMBERS.includes(r.Decl))
                    .map((r) => r.Parent || r.File));
            if (classes.size > 1)
                return { Refused: `${word} is declared in ${classes.size} classes -- this rename cannot tell which one a use means.` };
            if (rows.some((r) => r.Decl === "Control"))
                return { Refused: `A control is called ${word} too, so this.${word} would name two things.` };

            const handler = this.handlerOf(decl.File, word);
            if (handler)
                return { Refused: `${word} is ${handler.control}'s ${handler.event} handler -- rename the control, which carries its handlers along.` };
        }

        /* Every use, against the shapes the kind allows. */
        for (const row of rows) {
            if (row.Decl || row.At < 0) continue;

            const source = this.sourceOf(row.File);
            if (source === null) continue;

            const shape = this.shapeAt(source, row.At, word);

            if (shape === "key")
                return { Refused: `${word} is followed by a colon at ${row.File}:${row.Line} -- a key, a label or a ternary, and not a use this rename can attribute.` };

            if (shape === "bare" && this.shadowsIn(row.File, word))
                return { Refused: `${word} is a local in ${row.File} too -- this rename cannot tell a use from that binding.` };

            if (isMethod) {
                /* `this.greet` is the method; a bare use counts only in the
                 * file that declares it, where the class scope is the one it
                 * resolves in. */
                if (shape === "member")
                    return { Refused: `${word} is a member of another object at ${row.File}:${row.Line} -- this rename cannot tell whose.` };
                if (shape === "bare" && row.File !== decl.File)
                    return { Refused: `${word} is used bare at ${row.File}:${row.Line}, outside the class that declares it.` };
            } else {
                /* A class or a function is a name of the program's own scope:
                 * a use in front of a dot belongs to some object's member. */
                if (shape === "member")
                    return { Refused: `${word} is a member of another object at ${row.File}:${row.Line} -- a rename would change a property that is not this name.` };
            }
        }

        /* A class whose file is named after it moves with it: the file is where
         * a project's class is looked for, and `Safe.js` declaring `Guard` is
         * the kind of half a person finds a week later. Refused before anything
         * is written, so a name that cannot move cannot leave a half rename
         * behind; `renameFile` is the IDE's own road for the move. */
        const movesFile = decl.Decl === "Class" && Path.Stem(decl.File) === word;
        const folder    = Path.Parent(decl.File);
        const movedTo   = folder === "." ? `${to}.js` : Path.Join(folder, `${to}.js`);
        if (movesFile && File.Exists(Path.Join(this.ide.project, movedTo)))
            return { Refused: `${movedTo} already exists.` };

        /* Every file this writes, the forms that place the class and the
         * manifest included: one that cannot be is found out now. */
        const foreign = this.foreign([...rows.map((r) => r.File),
                                      ...(isMethod ? [] : ["project.btp"])]);
        if (foreign) return foreign;

        /* Nothing refused, so every row is written. `rewriteSource` is the one
         * road to a file, so the open tab and the disk move together. */
        const files = [];
        let   moved = 0;

        for (const name of new Set(rows.filter((r) => r.At >= 0).map((r) => r.File))) {
            this.ide.tabs.rewriteSource(name, (source) => {
                const done = this.replaceIn(source, word, to);
                moved += done.moved;
                return done.text;
            });
            files.push(name);
        }

        if (movesFile && this.ide.renameFile(decl.File, movedTo))
            files[files.indexOf(decl.File)] = movedTo;

        /*
         * And the forms that place the class as a control. They are rewritten
         * through `FormFiles.retypeForms` -- the same road F2 takes, which
         * already follows an open designer and a tab with unsaved work -- and
         * not by a second implementation here, which would be the one to get
         * the dirty tab wrong. `newFull` keeps the namespace the form spelled:
         * a class in `Widgets/Stepper.js` is placed as `Widgets.Stepper`.
         */
        if (decl.Decl === "Class" && placed) {
            const oldFull = placed.Type || word;
            const cut     = oldFull.lastIndexOf(".");
            const newFull = cut >= 0 ? oldFull.slice(0, cut + 1) + to : to;

            for (const file of this.ide.formFiles.retypeForms(oldFull, newFull, ""))
                if (!files.includes(file)) files.push(file);
        }

        /* And where the project starts: `main` and `startup` name what the
         * program declares, and the rename that left them behind left a
         * program that did not start. */
        if (!isMethod && this.ide.renameEntry(word, to)) files.push("project.btp");

        return { Moved: moved, Files: files };
    }

    /*
     * Whether a top-level name is a module's own: the file says `export` or
     * `import` somewhere, and no export of its own stands for this name.
     */
    privateTo(file, word) {
        const source = this.sourceOf(file);
        if (source === null) return false;

        const syms = Source.Symbols(source);
        if (!syms.some((s) => s.Kind === "Export" || s.Kind === "Import")) return false;
        return !syms.some((s) => s.Kind === "Export" && !s.From && s.Parent === word);
    }

    /*
     * Whether the method is a control's handler, which is the one method a
     * rename must not touch: the name *is* the binding, the runtime looks it up
     * by `<control>_<event>`, and moving it makes the handler dead code that
     * still looks wired. Answered from the `.form` beside the class and the
     * event list the control's class publishes, so it cannot drift.
     */
    handlerOf(file, word) {
        const form = this.ide.classes.formOf(file);
        if (!form) return null;

        const under = word.indexOf("_");
        if (under <= 0) return null;

        const control = word.slice(0, under);
        const event   = word.slice(under + 1);

        let root;
        try { root = File.LoadJson(Path.Join(this.ide.project, form)); }
        catch (e) { return null; }

        const node = this.ide.names.tableOf(root).find((n) => n.name === control);
        if (!node) return null;

        const events = this.ide.names.eventsOf(node.type) || [];
        return events.includes(event) ? { control, event } : null;
    }

    /*
     * Whether any library this project uses declares a top-level class or
     * function of that name. Read, never written: the answer exists so that a
     * rename cannot collide with one.
     */
    libraryDeclares(word) {
        for (const lib of this.ide.classes.libraries || []) {
            let files;
            try {
                files = Directory.Files(lib.dir, { Pattern: "*.js",
                                                   Recursive: true });
            } catch (e) {
                continue;
            }

            for (const file of files) {
                if (!ProjectFiles.isActive(file, lib.dir)) continue;
                let source;
                try { source = File.Load(file); } catch (e) { continue; }

                if (Source.Symbols(source).some(
                        (s) => s.Name === word &&
                               (s.Kind === "Class" || s.Kind === "Function")))
                    return true;
            }
        }
        return false;
    }

    /*
     * Whether the file declares a local -- a variable or a parameter -- of that
     * name, which is what makes a bare occurrence ambiguous.
     *
     * Conservative on purpose: any declaration anywhere in the file counts,
     * because refusing a rename is cheap and attributing a use to the wrong
     * binding is not. A parameter is read out of the scope's own list, which is
     * the parser's answer to *what does this function take*.
     */
    shadowsIn(name, word) {
        const source = this.sourceOf(name);
        if (source === null) return false;

        for (const s of Source.Symbols(source)) {
            if (s.Kind === "Variable" && s.Name === word) return true;
            if (s.Kind === "Scope" &&
                new Regex(/[^A-Za-z0-9_$]+/).Split((s.Params || "")).includes(word))
                return true;
        }
        return false;
    }

    /*
     * The shape of the occurrence at `at`: `this`, `member`, `key` or `bare`.
     *
     * Read from the original text, because the blanked copy has already turned
     * the dot of `this.greet` into a space -- and the character after the word
     * is what tells a key from a use.
     */
    shapeAt(source, at, word) {
        const before = source.slice(Math.max(0, at - 6), at);
        if (new Regex(/\.$/).IsMatch(before))
            return new Regex(/\bthis\.$/).IsMatch(before) ? "this" : "member";

        const after = source.slice(at + word.length);
        if (new Regex(/^[ \t]*:/).IsMatch(after) && !new Regex(/^[ \t]*::/).IsMatch(after))
            return "key";

        return "bare";
    }
}
