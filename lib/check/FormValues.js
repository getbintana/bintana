"use strict";

/*
 * What a `.form` value can be told about before the run, from what the class
 * table publishes: the values an enumerated property takes
 * (`Widget.PropertyOptions`) and the type each property declares (the
 * member's `Returns`). `Check` asks it of every `.form`, and the IDE's control
 * port of every value an agent sets, so the two refuse the same value with
 * the same sentence. Asked with no control built, so in either host.
 */

/* One `Widget.Members` per class, for the life of the process: the class
 * table does not change while it runs. */
const DECLARED = new Map();
const KEYS     = new Map();

export class FormValues {
    /*
     * Why a `.form` value of an enumerated property is not one of its values,
     * or `""` when it is -- or when nothing here can say (a property with no
     * values declared, a component of the project).
     *
     * **An error, because the run does not take it as written.** Measured
     * over the 162 enumerated properties of the runtime's classes
     * (2026-12-22): a value outside the list, or a number, is refused by every
     * setter, so the form does not load. `Label.Alignment` was the exception
     * until that day -- anything but `Center` or `Right` became `Left` without
     * a word, and `bintana-md` had `HAlign`'s `"Start"` and `"End"` there --
     * and refuses too now. The spelling is exact: every setter takes
     * another case and reads back the list's (`testEnumCase`), which is what
     * a save writes, but GtkSourceView's ids (`SourceEditor.Theme`,
     * `Language`) take none. The message says the list's.
     */
    /**
     * Why `value` is not one of the values `type.key` takes, as a sentence --
     * or `""` when it is, or when the property declares none.
     * @returns {string}
     */
    static notAnOption(type, key, value) {
        let options;
        try {
            options = Widget.PropertyOptions(type, key);
        } catch (e) {
            return "";
        }
        if (!Array.isArray(options) || options.length === 0 || options.includes(value))
            return "";

        const said = JSON.stringify(value);
        if (typeof value === "string") {
            const lower = value.toLowerCase();
            const spelled = options.find((o) => typeof o === "string" && o.toLowerCase() === lower);
            if (spelled !== undefined)
                return `${type}.${key} is ${said}: write ${JSON.stringify(spelled)}, ` +
                       `the spelling the list has and a save writes`;
        }
        const list = options.length <= 8
            ? options.map((o) => JSON.stringify(o)).join(", ")
            : `the ${options.length} that Widget.PropertyOptions("${type}", "${key}") lists`;
        return `${type}.${key} is ${said}, which is not one of its values: ${list}`;
    }

    /*
     * Why a `.form` value is not of the type its property declares (the
     * member's `Returns`: `Width -> number`), or `""` when it is -- or when
     * nothing here can say: a property that declares none, a type a `.form`
     * cannot hold (`Bitmap`), a component of the project.
     *
     * **An error in every case, because no mismatch is harmless on every
     * class.** Measured over the 245 designable properties (2026-12-22): every
     * boolean setter takes any value by its truth, so `"false"` is `true`; a
     * number setter refuses a word, a list or an object, takes `true` as `1`,
     * and 88 of 663 refuse even `"120"`; about half the text setters refuse a
     * number. A JSON value is asked as JSON: `X[]` is a list whose items are
     * X, `a|b` either, and `Decimal` is a number or its machine text, which is
     * what a `.form` carries for one.
     */
    /**
     * Why `value` is not of the type `type.key` declares, as a sentence that
     * says what to write -- or `""` when it is, or when nothing can say.
     * @returns {string}
     */
    static notOfType(type, key, value) {
        const declared = FormValues.returnsOf(type, key);
        if (!declared) return "";
        const each = declared.split("|");
        const known = (t) => t.endsWith("[]") ? known(t.slice(0, -2))
            : ["string", "number", "boolean", "object", "null", "undefined", "Decimal"].includes(t);
        if (!each.every(known)) return "";

        const fits = (v, t) => {
            if (t.endsWith("[]")) return Array.isArray(v) && v.every((x) => fits(x, t.slice(0, -2)));
            if (t === "Decimal") return typeof v === "number" || typeof v === "string";
            if (t === "object")  return v !== null && typeof v === "object" && !Array.isArray(v);
            if (t === "null")    return v === null;
            if (t === "undefined") return false;
            return typeof v === t;
        };
        if (each.some((t) => fits(value, t))) return FormValues.unknownKey(type, key, value);

        const said = JSON.stringify(value);
        const noun = (t) => t === "string" ? "text" : t === "number" ? "number"
            : t === "boolean" ? "true or false" : t === "object" ? "object" : t;
        const name = (t) => t.endsWith("[]") ? `a list of ${noun(t.slice(0, -2))}s`
            : t === "string" ? "text" : t === "boolean" ? "true or false"
            : t === "Decimal" ? "a number or its text" : `a ${noun(t)}`.replace("a object", "an object");
        const wanted = each.filter((t) => t !== "null" && t !== "undefined").map(name).join(" or ");
        if (declared === "boolean")
            return `${type}.${key} is ${said}, not true or false: the run takes any other ` +
                   `value by its truth, and this one would be ${!!value}`;
        if (declared === "number" && typeof value === "string" && value.trim() !== "" &&
            Number.isFinite(Number(value)))
            return `${type}.${key} is the text ${said}: write ${Number(value)}, a number -- ` +
                   `some setters refuse the text`;
        if (each.includes("string") && (typeof value === "number" || typeof value === "boolean"))
            return `${type}.${key} is ${said}, which is not text: write ${JSON.stringify(String(value))} ` +
                   `-- some setters refuse anything else`;
        return `${type}.${key} is ${said}, which is not ${wanted}`;
    }

    /*
     * Why an object given to `type.key`, or one of a list of them, has a key the
     * property does not (`Columns: [{ "text": "Name" }]`), or `""`: every setter
     * refuses it, so the form does not load.
     */
    static unknownKey(type, key, value, options = FormValues.keysOf(type, key)) {
        if (!options) return "";
        const object = (v) => v && typeof v === "object" && !Array.isArray(v);
        const menu   = options.has("children");
        const search = (list) => {
            for (let i = 0; i < list.length; i++) {
                const one = list[i];
                if (!object(one)) continue;
                const bad = Dictionary.Keys(one).find((k) => !options.has(k));
                /* An item of a menu is named, as the runtime names it. */
                const what = menu ? `menu: ${one.name || one.text || `item ${i}`}` : `${type}.${key}`;
                const said = bad !== undefined ? noOption(what, bad, options)
                    : menu && Array.isArray(one.children) ? search(one.children) : "";
                if (said) return said;
            }
            return "";
        };
        return search(Array.isArray(value) ? value : [value]);
    }

    /*
     * The same of the two blocks a `.form` keeps beside its controls: `menus`,
     * whose items are what `Menu` takes, and `actions`, the keys `Form.Actions`
     * declares.
     */
    static unknownInBlocks(root) {
        const out = [];
        if (Array.isArray(root.menus)) out.push(FormValues.unknownKey("Form", "Menu", root.menus));
        const keys = FormValues.keysOf("Form", "Actions");
        for (const a of Array.isArray(root.actions) ? root.actions : []) {
            const bad = keys && a ? Dictionary.Keys(a).find((k) => !keys.has(k)) : undefined;
            if (bad !== undefined) out.push(noOption(`actions: ${a.name}`, bad, keys));
        }
        return out.filter((said) => said);
    }

    /*
     * What is wrong with the `properties` of a part -- a `Timer`, a
     * `Connection`: what a `.form` keeps in `components`. **The part answers
     * itself**: one is made and given each value, as a drawing (nothing starts)
     * and as the loader does, so what is said is the setter's own sentence and
     * there is no second list of rules here. Any refusal and any name it has not
     * got stop the form from loading. A boolean is asked apart, since its setter
     * takes `"false"` by its truth.
     */
    /**
     * Why the values a `.form` gives a part of `type` would not be taken, one
     * sentence each; empty when they all are. `type` is one of
     * `FormPart.Types()`.
     * @returns {string[]}
     */
    static ofPart(type, properties) {
        const out   = [];
        const names = FormPart.Properties(type).filter((name) => name !== "Name");
        const part  = FormPart.New(type);
        part.__setDesigning(true);

        for (const key of Dictionary.Keys(properties || {})) {
            const value = properties[key];
            if (!names.includes(key)) {
                out.push(`${type} has no ${key}: the form will not load`);
                continue;
            }
            if (typeof part[key] === "boolean" && typeof value !== "boolean") {
                out.push(`${type}.${key} is ${JSON.stringify(value)}, not true or false: the ` +
                         `run takes any other value by its truth, and this one would be ${!!value}`);
                continue;
            }
            try { part[key] = value; }
            catch (e) { out.push(`${e.message}: the form will not load`); }
        }
        return out;
    }

    /* The keys of an object `type.key` takes (its `@options`), as a set, or
     * `null` for a property that declares none. */
    static keysOf(type, key) {
        FormValues.returnsOf(type, key);
        return KEYS.get(`${type}.${key}`) || null;
    }

    /**
     * The type `type.key` declares (`"number"`, `"string|string[]"`), or
     * `""` for none or for a class this process cannot answer for.
     * @returns {string}
     */
    static returnsOf(type, key) {
        let table = DECLARED.get(type);
        if (!table) {
            table = new Map();
            try {
                for (const m of Widget.Members(type)) {
                    if (m.Kind === "Property" && m.Returns) table.set(m.Name, m.Returns);
                    if (!m.Kind.startsWith("Method") && m.Kind !== "Static" &&
                        m.Options && m.Options.length) KEYS.set(`${type}.${m.Name}`, new Set(m.Options));
                }
            } catch (e) {
                /* a component of the project: nothing here can say */
            }
            DECLARED.set(type, table);
        }
        return table.get(key) || "";
    }
}
