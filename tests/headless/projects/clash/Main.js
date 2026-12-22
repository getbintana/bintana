"use strict";

/* A script, so its top level is the program's: `McpCall` is also what
   `lib/mcp` exports, and the run would stop at load. */
function McpCall(id) {
    return id;
}

class Ledger {
    total() { return 1; }
    count() { return 2; }
    total(rows) { return rows.length; }
}

function Main() {
    Console.WriteLine(String(new Ledger().count() + McpCall(1)));
}
