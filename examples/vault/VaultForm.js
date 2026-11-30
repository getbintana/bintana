/*
 * A password vault: entries kept encrypted on disk, and a key nobody types.
 *
 * ## Where each secret lives
 *
 *   the entries  `vault.sealed` in `Application.DataDirectory`, sealed by
 *                `Cipher` (`Sealed.js`): without the key it is noise, and
 *                with a wrong key or a changed byte it refuses to open
 *   the key      32 random bytes, kept by the desktop's own vault through
 *                `Keyring` -- the Secret Service on Linux, the Credential
 *                Manager on Windows, the Keychain on macOS -- under this
 *                application's id. Nothing in this folder can open the file.
 *
 * The first run makes the key and stores it; every later run asks the keyring
 * for it. `Keyring` answers through a callback, because the desktop's vault
 * may have to ask the person to unlock it first (or, the very first time on
 * a desktop, to choose a password for a new keyring) -- so the window opens
 * disabled, search and all, and `unlock` fills it once the key is in hand.
 *
 * **If the keyring has no key but the file is there**, the file cannot be
 * read by anybody, this program included: it says so and leaves the file
 * alone rather than starting a new vault over it.
 *
 * ## A password on the clipboard
 *
 * *Copy* puts the password on the clipboard and takes it off 20 seconds
 * later -- **if it is still there**. The clipboard is the whole desktop's, so
 * it is asked first (`Clipboard.Paste` answers through a callback): what the
 * person copied since is theirs and is not cleared.
 *
 * ## Saving
 *
 * There is no Save. Every change starts a half-second timer, and the file is
 * sealed again when the typing stops, and once more on closing if a save is
 * still due.
 *
 *   bintana examples/vault
 *   bintana examples/vault --selftest   # a key of its own and a temporary
 *                                       # file; the real keyring is not asked
 */
"use strict";

const COPY_SECONDS = 20;

class VaultForm extends Form {

    Form_Open() {
        this.entries = [];
        this.current = null;
        this.key     = "";
        this.filling = false;
        this.pending = null;
        this.test    = Application.Arguments.includes("--selftest");

        if (this.test) {
            this.Remember = false;
            this.path = File.Join(Environment.TempDirectory,
                                  `vault-selftest-${Environment.ProcessId}.sealed`);
            this.unlock(Sealed.newKey());
            Timer.After(0, () => this.selfTest());
            return;
        }

        this.path = File.Join(Application.DataDirectory, "vault.sealed");
        LblStatus.Text = Locale.Text("Asking {0} for the key...", Keyring.Provider);
        Keyring.Lookup(Application.Id, "key", (hex) => {
            if (hex) this.unlock(hex);
            else this.firstKey();
        });
    }

    /* No key in the keyring: a first run makes one, and a vault that is
     * already on disk is left as it is. */
    firstKey() {
        if (File.Exists(this.path)) {
            LblStatus.Text = Locale.Text("No key in {0}: the vault cannot be opened.",
                                         Keyring.Provider);
            Message.Error("{0} has no key for this vault, so it cannot be opened " +
                          "by anybody. The file is kept at\n{1}",
                          Keyring.Provider, this.path);
            return;
        }
        const hex = Sealed.newKey();
        Keyring.Store(Application.Id, "key", hex, (ok) => {
            if (ok) {
                this.unlock(hex);
                return;
            }
            /* A key that could not be kept would make every save unreadable
             * after the next start, so nothing is kept at all. */
            LblStatus.Text = Locale.Text("{0} did not take the key.", Keyring.Provider);
            Message.Error("{0} did not take the key, and a vault whose key is " +
                          "lost on closing is worse than none.", Keyring.Provider);
        });
    }

    unlock(hex) {
        try {
            this.entries = Sealed.open(this.path, hex);
        } catch (e) {
            LblStatus.Text = Locale.Text("The vault did not open.");
            Message.Error("The vault did not open: the key is not the one it " +
                          "was sealed with, or the file was changed.\n{0}", this.path);
            return;
        }
        this.key = hex;
        PnlBar.Enabled = true;
        this.refill();
        this.status();
        TxtFilter.SetFocus();
    }

    status(extra) {
        const where = this.test ? Locale.Text("a key of the self-test")
                                : Locale.Text("its key in {0}", Keyring.Provider);
        const said = Locale.Plural("{0} entry", "{0} entries", this.entries.length) +
                     ` · ${where} · ${Sealed.fingerprint(this.key)}`;
        LblStatus.Text = extra ? `${said} · ${extra}` : said;
    }

    /* --- the list ---------------------------------------------------------- */

    /* The entries the search finds, in the desktop's order of names. The row's
     * key is the entry's id, so a row is found again whatever it is called. */
    refill() {
        const needle = TxtFilter.Text.trim();
        const shown  = this.entries
            .filter((e) => !needle || Locale.Matches(e.Name, needle) ||
                           Locale.Matches(e.User, needle) || Locale.Matches(e.Url, needle))
            .sort((a, b) => Locale.Compare(a.Name, b.Name));

        LstEntries.Clear();
        for (const e of shown) LstEntries.Add(e.Name || Locale.Text("(no name)"), e.Id);
        /* The entry being edited stays selected while the search still
         * shows it; one the search hides is put away. (`Key` refuses a row
         * that is not there, so the row is looked for first.) */
        if (this.current) {
            if (this.rowOf(this.current.Id) >= 0) LstEntries.Key = this.current.Id;
            else this.show(null);
        }
    }

    TxtFilter_Change() { this.refill(); }

    LstEntries_Select() {
        this.show(this.entries.find((e) => e.Id === LstEntries.Key) || null);
    }

    /* One entry into the fields, or none. `filling` keeps the fields' own
     * `Change` from writing what is being shown back as an edit. */
    show(entry) {
        this.current = entry;
        this.filling = true;
        TxtName.Text     = entry ? entry.Name : "";
        TxtUser.Text     = entry ? entry.User : "";
        TxtPassword.Text = entry ? entry.Password : "";
        TxtUrl.Text      = entry ? entry.Url : "";
        TxtNote.Text     = entry ? entry.Note : "";
        this.filling = false;

        TglShow.Active = false;
        PnlDetail.Enabled = !!entry;
        BtnDelete.Enabled = !!entry;
    }

    BtnAdd_Click() {
        if (!this.key) return;
        const entry = { Id: Random.Uuid(), Name: Locale.Text("New entry"), User: "",
                        Password: Sealed.password(20), Url: "", Note: "" };
        this.entries.push(entry);
        TxtFilter.Text = "";
        this.current = entry;
        this.refill();
        LstEntries.Key = entry.Id;
        TxtName.SetFocus();
        TxtName.SelectAll();
        this.changed();
    }

    BtnDelete_Click() {
        const entry = this.current;
        if (!entry) return;
        Confirm.Ask(Locale.Text("Delete {0}? Its password is gone for good.", entry.Name),
                    () => {
                        this.entries = this.entries.filter((e) => e !== entry);
                        this.show(null);
                        this.refill();
                        this.changed();
                    },
                    { Title: Locale.Text("Delete the entry"), Accept: Locale.Text("Delete") });
    }

    /* --- the fields -------------------------------------------------------- */

    TxtName_Change() {
        if (!this.edit("Name", TxtName.Text)) return;
        const at = this.rowOf(this.current.Id);
        if (at >= 0) LstEntries.SetText(at, this.current.Name || Locale.Text("(no name)"));
    }
    TxtUser_Change()     { this.edit("User", TxtUser.Text); }
    TxtPassword_Change() { this.edit("Password", TxtPassword.Text); }
    TxtUrl_Change()      { this.edit("Url", TxtUrl.Text); }
    TxtNote_Change()     { this.edit("Note", TxtNote.Text); }

    edit(field, value) {
        if (this.filling || !this.current || this.current[field] === value) return false;
        this.current[field] = value;
        this.changed();
        return true;
    }

    rowOf(id) {
        for (let i = 0; i < LstEntries.Count; i++)
            if (LstEntries.KeyAt(i) === id) return i;
        return -1;
    }

    TglShow_Click() { TxtPassword.Password = !TglShow.Active; }

    BtnGenerate_Click() { TxtPassword.Text = Sealed.password(20); }

    BtnCopy_Click() {
        const password = TxtPassword.Text;
        if (!password) return;
        Clipboard.Copy(password);
        this.status(Locale.Text("copied; the clipboard forgets it in {0} s", COPY_SECONDS));
        Timer.After(COPY_SECONDS * 1000, () => Clipboard.Paste((now) => {
            if (now === password) Clipboard.Copy("");
            if (this.Visible) this.status();
        }));
    }

    /* --- saving ------------------------------------------------------------ */

    /* A change seals the file again when the typing has stopped for half a
     * second: one save for a word, not one per letter. */
    changed() {
        if (this.pending) this.pending.Stop();
        this.pending = Timer.After(500, () => this.save());
    }

    save() {
        this.pending = null;
        try {
            Sealed.save(this.path, this.key, this.entries);
        } catch (e) {
            Message.Error("The vault was not saved:\n{0}", e.message);
            return;
        }
        this.status(Locale.Text("saved"));
    }

    Form_Close() {
        if (this.pending) {
            this.pending.Stop();
            this.save();
        }
        return false;
    }

    /* --- --selftest -------------------------------------------------------- */

    /*
     * The vault without the keyring: a key made here, a file in the temporary
     * folder, and the window driven through its own handlers. Prints
     * `vault: ok` and exits 0, or names what was wrong.
     */
    selfTest() {
        Application.OnError = (message) => {
            Logger.Error(`vault: ${message}`);
            Application.Quit(1);
        };
        const wrong = [];
        const check = (what, ok) => { if (!ok) wrong.push(what); };

        check("a new vault is empty", this.entries.length === 0 && LstEntries.Count === 0);

        this.BtnAdd_Click();
        const made = this.entries[0];
        check("Add makes an entry, selected", this.entries.length === 1 &&
                                              LstEntries.Key === made.Id);
        check("with a 20-character password from the alphabet",
              made.Password.length === 20 &&
              [...made.Password].every((c) => PASSWORD_ALPHABET.includes(c)));
        check("and two passwords differ", Sealed.password(20) !== Sealed.password(20));

        TxtName.Text = "Mail";
        TxtUser.Text = "ada@example.org";
        check("typing in a field edits the entry", made.Name === "Mail" &&
                                                  made.User === "ada@example.org");
        check("and renames its row", LstEntries.Text === "Mail");

        this.save();
        const back = Sealed.open(this.path, this.key);
        check("the file opens again with the key", back.length === 1 &&
                                                   back[0].User === "ada@example.org");
        const sealed = File.LoadBytes(this.path);
        const userHex = [..."ada@example.org"]
            .map((c) => c.charCodeAt(0).toString(16).padStart(2, "0")).join("");
        check("and is sealed: Cipher's marker, and no user name in it",
              sealed.Slice(0, 4).ToText() === "BTA1" && !sealed.ToHex().includes(userHex));

        let refused = false;
        try { Sealed.open(this.path, Sealed.newKey()); } catch (e) { refused = true; }
        check("another key is refused", refused);

        const changedCopy = `${this.path}.changed`;
        const hex = sealed.ToHex();
        const flipped = hex.slice(0, -2) + (hex.slice(-2) === "00" ? "01" : "00");
        File.SaveBytes(changedCopy, Bytes.FromHex(flipped));
        refused = false;
        try { Sealed.open(changedCopy, this.key); } catch (e) { refused = true; }
        check("a changed byte is refused", refused);
        File.Delete(changedCopy);

        TxtFilter.Text = "ada";
        check("the search finds by user", LstEntries.Count === 1);
        TxtFilter.Text = "nothing like it";
        check("and hides what it does not find", LstEntries.Count === 0);
        TxtFilter.Text = "";

        LstEntries.Key = made.Id;
        this.BtnCopy_Click();
        Clipboard.Paste((text) => {
            check("Copy puts the password on the clipboard", text === made.Password);
            File.Delete(this.path);
            print(wrong.length ? `vault: wrong: ${wrong.join("; ")}` : "vault: ok");
            Application.Quit(wrong.length ? 1 : 0);
        });
    }
}
