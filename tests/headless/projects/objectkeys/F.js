class F extends Form {
    Form_Open() {
        T.Columns = [{ Text: "Name", width: 120 }, { Text: "Size", Align: "Right" }];
        this.T.CurrentCell = { Row: 0, column: 1 };
        G.Columns = [{ Text: "Sum", Total: "sum" }, { Text: "N", total: "sum" }];

        B.Menu = [{ name: "MnuA", text: "A", Enabled: false },
                  { text: "More", children: [{ name: "MnuB", enable: false }] }];
        T.HeaderMenu = [{ name: "MnuC", label: "C" }];

        const own = new TableView();
        own.Columns = [
            { Text: "Name" },
            { title: "City" },
        ];

        /* Nothing to say: every key is one, or only the run knows. */
        const wide = { Width: 200 };
        Fine.Columns = [{ Text: "Name", ...wide }, wide, { Text: "N", Editor: { Kind: "Number", Min: 0 } }];
        Fine.Columns = ["A", "B"].map((t) => ({ Text: t }));
        wide.Columns = [{ whatever: 1 }];
        this.Columns = { whatever: 1 };
    }
}
