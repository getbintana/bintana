/*
 * The menu editor.
 *
 * Menus are not widgets -- a GTK4 menu is a model wired to actions -- so there is
 * nothing on the surface to drag into place, and what the designer edits is the
 * spec itself: the same `menus` array the .form carries and the loader reads.
 *
 * The board does *show* the bar (MenuBar), which is a different question: a
 * preview is ordinary widgets and a real popover, and it is where most people
 * will click to get here.  What it cannot be is the editor -- reordering and
 * renaming a tree is what this dialog is for.
 *
 * Like every other dialog here, this is a Bintana form and not a runtime
 * primitive.  It works on a copy and hands it back on OK, so Cancel costs
 * nothing and the designer's undo has exactly one edit to record.
 */
"use strict";

/* An item's name is the prefix of its handler, so it has to be an identifier. */
const MENU_IDENT = new Regex(/^[A-Za-z_$][A-Za-z0-9_$]*$/);

/* What a separator looks like in the tree: it has no text of its own. */
const MENU_RULE = "—————";

export class MenuForm extends Form {

    /* MenuForm.edit(menus, (spec, renames) => ..., (name) => ...); an `onAccept`
     * that answers `false` refused, and the dialog stays with the edit in it. */
    static edit(menus, onAccept, onOpenHandler) {
        const dlg = new MenuForm();

        /* A copy: Cancel has to leave the form exactly as it was. */
        dlg.menus           = JSON.parse(JSON.stringify(menus || []));
        /* What each item was called when the dialog opened, by the item: moving
         * one about the tree keeps the object, so OK can say what was renamed. */
        dlg.from            = new Map();
        dlg.eachNamed((node) => dlg.from.set(node, node.name));
        dlg.onAccept        = onAccept;
        dlg.onOpenHandler   = onOpenHandler;
        dlg.Modal           = true;

        dlg.Show();
        dlg.fillTree();
        return dlg;
    }

    /* The hint is the `.form`'s, where the loader translates it: assigned here
     * from a constant, it was the one paragraph of this dialog no catalogue
     * could reach, English in the Spanish IDE. */
    Form_Open() {
        this.muted = false;
    }

    /* --- the spec, addressed by path ---------------------------------------
     *
     * A tree key is the path of indices to the node: "2" is the third menu,
     * "2/0/1" the second child of the first child of it.  Keys have to be
     * unique and the tree is rebuilt after every change, so a path is both the
     * address and the identity.
     */

    /* The array that holds the node at `path`, and its index in it. */
    listFor(path) {
        const parts = String(path).split("/").map(Number);
        let   list  = this.menus;

        for (let i = 0; i < parts.length - 1; i++) {
            const node = list[parts[i]];
            if (!node) return { list: [], index: -1 };
            node.children = node.children || [];
            list = node.children;
        }
        return { list, index: parts[parts.length - 1] };
    }

    nodeAt(path) {
        if (!path) return null;
        const { list, index } = this.listFor(path);
        return list[index] || null;
    }

    labelOf(node) {
        if (node.separator) return MENU_RULE;
        return node.text || node.name || "(no text)";
    }

    /* `visit(node)` for every item with a name, at any depth. */
    eachNamed(visit, list = this.menus) {
        for (const node of list) {
            if (node.name) visit(node);
            if (Array.isArray(node.children)) this.eachNamed(visit, node.children);
        }
    }

    /* `[old, new]` for every item that was here and is called something else. */
    renames() {
        const out = [];
        this.eachNamed((node) => {
            const was = this.from.get(node);
            if (was && was !== node.name) out.push([was, node.name]);
        });
        return out;
    }

    /* Every name in use, so a new item can be given one that is not. */
    allNames(list = this.menus, out = []) {
        for (const node of list) {
            if (node.name) out.push(node.name);
            if (Array.isArray(node.children)) this.allNames(node.children, out);
        }
        return out;
    }

    freshName() {
        const taken = this.allNames();
        let n = 1;
        while (taken.includes(`Mnu${n}`)) n++;
        return `Mnu${n}`;
    }

    /* --- the tree ---------------------------------------------------------- */

    fillTree(select) {
        this.muted = true;
        Tree.Clear();

        const walk = (list, prefix) => {
            list.forEach((node, i) => {
                const key = prefix === "" ? `${i}` : `${prefix}/${i}`;
                Tree.Add(key, this.labelOf(node), prefix === "" ? undefined : prefix);
                if (Array.isArray(node.children)) walk(node.children, key);
            });
        };
        walk(this.menus, "");
        this.muted = false;

        if (select && Tree.Exists(select)) Tree.Key = select;
        else this.showNode(null);
    }

    /* The fields describe the selection; a separator has nothing to describe. */
    showNode(path) {
        const node = this.nodeAt(path);
        const editable = !!node && !node.separator;
        const submenu  = !!node && Array.isArray(node.children);

        this.selectedPath = node ? path : null;

        const dynamic = !!(node && node.dynamic);
        const plain   = editable && !submenu;

        TxtText.Enabled     = editable;
        TxtName.Enabled     = plain;
        /* An accelerator can only name a command that takes no argument, so the
         * kinds that are many commands cannot have one. */
        TxtShortcut.Enabled = plain && !dynamic;
        /* A submenu's entries are its children, so it cannot also fill its own. */
        ChkDynamic.Enabled  = plain;
        /*
         * A tick is a state on one item; a dynamic item's state is *which* of its
         * entries was chosen, which is what radio marks.  So the two exclude each
         * other, and radio says nothing without dynamic -- the same rules the
         * loader enforces, offered here as fields that go grey instead of as an
         * error on OK.
         */
        ChkCheck.Enabled = plain && !dynamic;
        ChkRadio.Enabled = plain && dynamic;

        TxtText.Text     = node && !node.separator ? (node.text || "") : "";
        TxtName.Text     = node && !submenu ? (node.name || "") : "";
        TxtShortcut.Text = node && !submenu ? this.shortcutText(node) : "";
        ChkDynamic.Active = dynamic;
        ChkCheck.Active   = !!(node && node.check);
        ChkRadio.Active   = !!(node && node.radio);

        const has = !!node;
        BtnDelete.Enabled = has;
        BtnUp.Enabled     = has;
        BtnDown.Enabled   = has;
    }

    /* `shortcut` is one accelerator or a list of them; the field shows a list
     * comma separated, which is also how it is read back. */
    shortcutText(node) {
        if (Array.isArray(node.shortcut)) return node.shortcut.join(", ");
        return node.shortcut || "";
    }

    Tree_Select() {
        if (this.muted) return;
        this.showNode(Tree.Key);
    }

    /* The RAD gesture, the same one the canvas has: double click and you are
     * writing what it does.  The edit is applied first -- writing a handler for
     * an item that a Cancel would take away again is a trap. */
    Tree_Activate() {
        const node = this.nodeAt(Tree.Key);
        if (!node || node.separator || Array.isArray(node.children)) return;
        if (!node.name) return;

        const name = node.name;
        if (!this.accept()) return;
        if (this.onOpenHandler) this.onOpenHandler(name);
    }

    /* --- editing ----------------------------------------------------------- */

    /*
     * Where a new node goes: inside the selected submenu, because that is what
     * selecting a submenu and pressing Item means; next to the selected item
     * otherwise; at the end of the bar with nothing selected.
     */
    insert(node) {
        const path = this.selectedPath;
        let   list = this.menus, index = this.menus.length, key = `${index}`;

        if (path) {
            const at     = this.listFor(path);
            const target = at.list[at.index];

            if (target && Array.isArray(target.children)) {
                list  = target.children;
                index = list.length;
                key   = `${path}/${index}`;
            } else {
                list  = at.list;
                index = at.index + 1;

                const parts = String(path).split("/");
                parts[parts.length - 1] = String(index);
                key = parts.join("/");
            }
        }

        list.splice(index, 0, node);
        this.fillTree(key);
    }

    /*
     * **A menu on the bar, at its end, whatever is selected.** `Submenu`
     * goes where the selection says -- inside a selected menu -- and the tree
     * always has a selection once it has a row, so with one menu on the bar
     * there was no gesture left that made a second: the walkthrough's *Ayuda*
     * landed inside *Archivo*. The bar is the one place every menu bar needs
     * a second thing in.
     */
    BtnMenu_Click() {
        this.menus.push({ text: "Menu", children: [] });
        this.fillTree(`${this.menus.length - 1}`);
    }

    BtnItem_Click() {
        this.insert({ name: this.freshName(), text: "Item" });
    }

    BtnSubmenu_Click() {
        this.insert({ text: "Submenu", children: [] });
    }

    BtnSeparator_Click() {
        this.insert({ separator: true });
    }

    BtnDelete_Click() {
        if (!this.selectedPath) return;
        const { list, index } = this.listFor(this.selectedPath);
        list.splice(index, 1);
        this.fillTree();
    }

    move(by) {
        if (!this.selectedPath) return;

        const { list, index } = this.listFor(this.selectedPath);
        const to = index + by;
        if (to < 0 || to >= list.length) return;

        [list[index], list[to]] = [list[to], list[index]];

        const parts = String(this.selectedPath).split("/");
        parts[parts.length - 1] = String(to);
        this.fillTree(parts.join("/"));
    }

    BtnUp_Click()   { this.move(-1); }
    BtnDown_Click() { this.move(1); }

    /*
     * The fields apply on Enter **and on leaving them**, like the designer's
     * property grid: applying on every keystroke would rename an item once per
     * letter, and applying on Enter alone lost what was typed -- *Archivo* in
     * the text, a click on *Item*, and the menu was still *Menu* (measured
     * 2026-11-25, on the walkthrough's first menu).
     *
     * **The row is relabelled, not the tree rebuilt.** Leaving the field is
     * the press of whatever was clicked next; rebuilding the rows under a
     * click on one of them would take the row from under the pointer.
     */
    relabel() {
        const node = this.nodeAt(this.selectedPath);
        if (node) Tree.SetText(this.selectedPath, this.labelOf(node));
    }

    TxtText_Activate() {
        const node = this.nodeAt(this.selectedPath);
        if (!node || node.text === TxtText.Text) return;
        node.text = TxtText.Text;
        this.relabel();
    }
    TxtText_LostFocus()     { this.TxtText_Activate(); }
    TxtName_LostFocus()     { this.TxtName_Activate(); }
    TxtShortcut_LostFocus() { this.TxtShortcut_Activate(); }

    TxtName_Activate() {
        const node = this.nodeAt(this.selectedPath);
        if (!node) return;

        const name = TxtName.Text.trim();
        if (name && !MENU_IDENT.IsMatch(name)) {
            Message.Error("\"{0}\" is not usable as a menu item name.", name);
            TxtName.Text = node.name || "";
            return;
        }
        if (name && this.allNames().filter((n) => n === name).length &&
            name !== node.name) {
            Message.Error("{0} is already used by another item.", name);
            TxtName.Text = node.name || "";
            return;
        }

        if (name) node.name = name;
        else      delete node.name;
        this.relabel();
    }

    TxtShortcut_Activate() {
        const node = this.nodeAt(this.selectedPath);
        if (!node) return;

        /* One accelerator stays a string; several become a list, which is what
         * the format takes and what a desktop that steals a key needs. */
        const parts = TxtShortcut.Text.split(",")
                          .map((s) => s.trim()).filter(Boolean);

        if (parts.length === 0)      delete node.shortcut;
        else if (parts.length === 1) node.shortcut = parts[0];
        else                         node.shortcut = parts;
    }

    /*
     * The three boxes that say what kind of item it is.
     *
     * Each one leaves first, before deciding: an edit that changes nothing is not
     * an edit, and `showNode` fills these fields by assigning `Value` -- which
     * raises Click exactly as a person would.  Checking against what the node
     * already says is what tells the two apart, and it does not depend on when
     * the signal arrives.
     */
    ChkDynamic_Click() {
        const node = this.nodeAt(this.selectedPath);
        if (!node || !!node.dynamic === ChkDynamic.Active) return;

        if (ChkDynamic.Active) {
            node.dynamic = true;
            delete node.check;      /* its state is which entry, not on or off */
        } else {
            delete node.dynamic;
            delete node.radio;      /* and with no entries there is none to mark */
        }
        this.showNode(this.selectedPath);
    }

    ChkCheck_Click() {
        const node = this.nodeAt(this.selectedPath);
        if (!node || !!node.check === ChkCheck.Active) return;

        if (ChkCheck.Active) {
            node.check = true;
            delete node.dynamic;
            delete node.radio;
        } else {
            delete node.check;
        }
        this.showNode(this.selectedPath);
    }

    ChkRadio_Click() {
        const node = this.nodeAt(this.selectedPath);
        if (!node || !!node.radio === ChkRadio.Active) return;

        if (ChkRadio.Active) {
            /* Radio is what a dynamic item's mark is called, so asking for one
             * asks for the other: the loader refuses radio on its own. */
            node.radio   = true;
            node.dynamic = true;
            delete node.check;
        } else {
            delete node.radio;
        }
        this.showNode(this.selectedPath);
    }

    /* --- accepting ---------------------------------------------------------- */

    /* Which of an item's or a command's shortcuts are not one. A scratch button
     * is asked, whose `Shortcut` is read by the same reader as the loader's. */
    static badShortcuts(shortcut) {
        const probe = new Button();
        return (Array.isArray(shortcut) ? shortcut : [shortcut || ""]).filter((key) => {
            try { probe.Shortcut = key; return false; } catch (e) { return true; }
        });
    }

    /*
     * What the loader would refuse, refused here instead: an item that is
     * neither a submenu nor named has no action to raise, and a name used twice
     * would make two items dispatch to one handler.
     */
    problems() {
        const seen = [];
        const bad  = [];

        const walk = (list) => {
            for (const node of list) {
                if (node.separator) continue;

                const submenu = Array.isArray(node.children);

                if (!node.text) bad.push("An item has no text.");
                if (!submenu && !node.name) {
                    bad.push(`"${node.text}" needs a name, or a submenu of its own.`);
                }
                if (node.name) {
                    if (!MENU_IDENT.IsMatch(node.name)) {
                        bad.push(`"${node.name}" is not usable as a name.`);
                    } else if (seen.includes(node.name)) {
                        bad.push(`${node.name} is used by more than one item.`);
                    }
                    seen.push(node.name);
                }
                for (const key of MenuForm.badShortcuts(node.shortcut))
                    bad.push(Locale.Text("{0}: \"{1}\" is not a shortcut.",
                                         node.name || node.text || "", key));
                if (submenu) walk(node.children);
            }
        };
        walk(this.menus);
        return bad;
    }

    accept() {
        const bad = this.problems();
        if (bad.length) {
            Message.Error(bad.join("\n"));
            return false;
        }

        if (this.onAccept && this.onAccept(this.menus, this.renames()) === false)
            return false;
        this.dismiss();
        return true;
    }

    dismiss() { this.Close(); }

    BtnOk_Click()     { this.accept(); }
    BtnCancel_Click() { this.dismiss(); }

}
