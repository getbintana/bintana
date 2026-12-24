/* Runs the statement it is given, for tests/spell.sh. Two processes are the
 * point: what `Add` wrote is read by the next one. */
function Main() {
    const words = (text, language) =>
        Spell.Scan(text, language).map((r) => r.Word).join();
    const say = {
        list: () => Spell.Languages()
            .map((l) => `${l.Code}=${l.Name}${l.Grammar ? "+" : ""}`).join("|"),
        used: () => Spell.Language,
        scan: (language, text) => words(text, language),
        fix:  (language, word) => Spell.Corrections(word, language).join(),
        add:  (language, word) => {
            const other = "tlh_XX";
            Spell.Check("a", other);        /* loaded before the word is added */
            Spell.Add(word, language);
            return words(word, language) + words(word, other);
        },
        ignore: (language, word) => {
            Spell.Ignore(word, language);
            return words(word, language);
        },
        refused: (language, word) => {
            try { Spell.Add(word, language); } catch (error) { return "refused"; }
            return "taken";
        },
        /* The rules are loaded after the words, over what was done to them. */
        late: (language, text) => {
            const kb = () => Number.parseInt(File.Load("/proc/self/status").split("VmRSS:")[1], 10);
            Spell.Ignore("zzother", language);
            const before = kb();
            const found  = Spell.Grammar(text, language).length;
            return `${found} ${words("zzother zzword", language)} ` +
                   (kb() - before > 20000 ? "waited" : "loaded before");
        },
        grammar: (language) => Spell.Grammar("hola hola", language).length,
    };
    const [what, ...rest] = Application.Arguments;

    Console.WriteLine(`=${say[what](...rest)}`);
}
