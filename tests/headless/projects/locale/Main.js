"use strict";

/* Run under LANG=es_AR.UTF-8 by tests/headless.sh, in both hosts, which must
 * print the same. The core used to run every `main` in the C locale: 1234.50,
 * an English month, and names sorted by byte. */
function Main() {
    Console.WriteLine(`Number: ${Locale.Number(1234.5, 2)}`);
    /* The minus where the locale says: before the symbol, and none on a zero. */
    for (const n of [-1234.5, new Decimal("-1234.50"), -0.004, 0.3 - 0.1 - 0.2])
        Console.WriteLine(`Money: ${Locale.Currency(n)} | ${Locale.Number(n, 2)}`);
    for (const text of ["-1.234,50", "-$ 1.234,50", "$ -1.234,50", "$ 1.234,50-", "($ 1.234,50)", "-($ 1)", "$ -1-"])
        Console.WriteLine(`Read: ${text} = ${Locale.Parse(text, { Currency: true })}`);
    /* What this desktop writes, it reads: nl_NL, en_HK and ar_EG put the
     * minus in three other places. */
    const own = Locale.Currency(-1234.5);
    Console.WriteLine(`Own: ${own} = ${Locale.Parse(own, { Currency: true })}`);
    const back = Locale.Currency(-1234.5, { Symbol: "US$" });
    Console.WriteLine(`Another: ${back} = ${Locale.Parse(back, { Symbol: "US$" })}`);
    Console.WriteLine(`Plain: ${Locale.Number(-5, { Prefix: "#" })} ${Locale.Parse("5-")}`);
    Console.WriteLine(`Month: ${Locale.Date(new Date(2026, 7, 31), "Month")}`);
    Console.WriteLine(`Sorted: ${["Main.js", "lib", "alpha", "Zeta"].sort(Locale.Compare).join(" ")}`);
}
