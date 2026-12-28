"use strict";

/*
 * What the IDE's control port publishes: the twenty-six tools as a client sees
 * them -- name, description, the JSON Schema of the arguments and the kind of
 * tool (read only, destructive) -- and nothing they do. `ControlPort` is what
 * they do; this is the text a model reads to choose one, kept apart because it
 * is most of the length and reviewed as prose, not as code.
 *
 * Every tool is `OpenWorld: false` (`ControlPort.start` adds it): none reaches
 * outside the IDE.
 */
export class ControlTools {

    /** Every tool, in the order `tools/list` answers them. */
    static definitions() {
        return Definitions();
    }

    /** Their names, for a sentence that lists them. */
    static names() {
        return Definitions().map((tool) => tool.name);
    }
}

function Schema(properties, required) {
    return {
        type: "object",
        properties: properties,
        required: required || [],
        additionalProperties: false
    };
}

function Text(description) {
    return { type: "string", description: description };
}

function Definitions() {
    return [
        {
            name: "ide_state",
            options: { Title: "IDE state", ReadOnly: true, Idempotent: true },
            description: "The IDE as it is now: the project, every open tab " +
                "and whether it is dirty, the form in the designer with its " +
                "class, file, dirty mark, selection and every control with " +
                "its type and geometry. Call it first, and after an edit to " +
                "see what changed.",
            inputSchema: Schema({})
        },
        {
            name: "ide_classes",
            options: { Title: "What can be placed", ReadOnly: true, Idempotent: true },
            description: "The classes the designer can place: the palette's " +
                "tabs as this build offers them, and the components of the " +
                "project and its libraries. Ask it before ide_add_control.",
            inputSchema: Schema({})
        },
        {
            name: "ide_describe",
            options: { Title: "Describe a class", ReadOnly: true, Idempotent: true },
            description: "One class as the IDE knows it, with the description " +
                "the editor's completion shows a person: every property with " +
                "its Type (number, boolean, string, string[], a|b for either) " +
                "and the values it accepts when it has a list, every event with " +
                "its arguments, every method with its signature.",
            inputSchema: Schema({
                type: Text("The class, such as Button, TableView or a component of the project."),
                only: { type: "string", enum: ["properties", "events", "methods"],
                        description: "Optional: just that part." }
            }, ["type"])
        },
        {
            name: "ide_get_control",
            options: { Title: "Read a control", ReadOnly: true, Idempotent: true },
            description: "A control of the form in the designer as the .form " +
                "would hold it: its properties (those that differ from a fresh " +
                "control), its children, the events it raises and the handlers " +
                "the code already has for it. Without `control`, the form's own " +
                "properties.",
            inputSchema: Schema({
                control: Text("Optional: the control's name.")
            })
        },
        {
            name: "ide_new_project",
            options: { Title: "New project", Destructive: false },
            description: "Creates a Bintana project from nothing, the same " +
                "road the New project dialog takes: project.btp, the " +
                "metainfo, app.css, forms/Form1.form and its .js, registered " +
                "in sources, and the form opened in the designer. The " +
                "directory must be new or empty; unsaved tabs and a malformed " +
                "id are refused with a sentence instead of a dialog.",
            inputSchema: Schema({
                directory: Text("An absolute path for the new project folder."),
                id: Text("Optional: the reverse-DNS application id, such as " +
                    "io.github.you.App. One is proposed from the folder name."),
                description: Text("Optional: one sentence for project.btp and " +
                    "the metainfo."),
                console: {
                    type: "boolean",
                    description: "Optional: a `main` project with no window, " +
                        "instead of a form application."
                }
            }, ["directory"])
        },
        {
            name: "ide_open_form",
            options: { Title: "Open a form", ReadOnly: true, Idempotent: true },
            description: "Opens a form in the designer, by class name or " +
                ".form file, and switches to it. The IDE's own tab, canvas " +
                "and property grid come with it.",
            inputSchema: Schema({
                form: Text("The form's class name, or its .form file.")
            }, ["form"])
        },
        {
            name: "ide_new_form",
            options: { Title: "New form", Destructive: false },
            description: "Adds a form (or a component) to the open project: " +
                "writes the .form and its .js, registers the source and opens " +
                "it in the designer. The class name is the file name.",
            inputSchema: Schema({
                class: Text("The class name, such as Dialog1 or InvoiceForm."),
                folder: Text("Optional: the folder, `forms` by default."),
                component: {
                    type: "boolean",
                    description: "Optional: write a Component instead of a Form."
                }
            }, ["class"])
        },
        {
            name: "ide_add_control",
            options: { Title: "Add a control", Destructive: false },
            description: "Adds a control to the form in the designer, through " +
                "the designer itself: it is placed, selected, appears on the " +
                "canvas and the tab is marked dirty, with one undo step. " +
                "Nothing is written to the .form until ide_save. Properties " +
                "are checked against the widget class before they are set.",
            inputSchema: Schema({
                type: Text("The widget class, such as Button or TextBox."),
                name: Text("Optional: the control's name. Without one the " +
                    "designer's own unique name is kept."),
                properties: {
                    type: "object",
                    description: "Properties to set, such as " +
                        "{ \"Text\": \"Open\", \"X\": 12, \"Y\": 12 }."
                },
                parent: Text("Optional: the name of a container control to " +
                    "put it in. Without one it goes on the form.")
            }, ["type"])
        },
        {
            name: "ide_set_properties",
            options: { Title: "Set properties", Destructive: false, Idempotent: true },
            description: "Sets properties of a control of the live form, or of " +
                "the form itself when `control` is empty, **as one edit**: one " +
                "undo step, and all or none -- each value must be of the " +
                "property's Type and one of its values, as `bintana check` asks " +
                "of a .form (\"false\" is not a boolean: send false), then goes " +
                "through the widget's own setter, and the first refused puts back " +
                "the rest. ide_describe says which properties a class has, their " +
                "types and values. The tab becomes dirty; ide_save writes it. " +
                "**`Name` is a rename**, the property grid's: the handlers move " +
                "with it in the .js, the form is saved, and the designer's undo " +
                "is cleared.",
            inputSchema: Schema({
                control: Text("A control's name, or empty for the form."),
                properties: {
                    type: "object",
                    description: "Property names and values, such as " +
                        "{ \"Text\": \"Save\", \"Width\": 120, \"X\": 16 }."
                }
            }, ["properties"])
        },
        {
            name: "ide_select",
            options: { Title: "Select a control", ReadOnly: true, Idempotent: true },
            description: "Selects a control in the designer, scrolling it " +
                "into view, so the property grid and the canvas show it.",
            inputSchema: Schema({
                control: Text("The control's name.")
            }, ["control"])
        },
        {
            name: "ide_delete",
            options: { Title: "Delete a control", Destructive: true },
            description: "Deletes a control from the live form, with its " +
                "children, and marks the tab dirty. The handlers in the .js " +
                "stay, as the IDE keeps them on a Delete.",
            inputSchema: Schema({
                control: Text("The control's name. Empty uses the selection.")
            })
        },
        {
            name: "ide_undo",
            options: { Title: "Undo", Destructive: false },
            description: "Undoes the last edit of the form in the designer, " +
                "as Ctrl+Z does. A rename cleared the history.",
            inputSchema: Schema({})
        },
        {
            name: "ide_redo",
            options: { Title: "Redo", Destructive: false },
            description: "Redoes what ide_undo took back.",
            inputSchema: Schema({})
        },
        {
            name: "ide_add_handler",
            options: { Title: "Add an event handler", Destructive: false, Idempotent: true },
            description: "Writes an empty <Control>_<Event>() method into the " +
                "form's class and opens the .js tab at it, the same road the " +
                "Events page takes. The .form is saved first if it is dirty, " +
                "so the pair never describes different forms. **The body is " +
                "written with ide_set_method** (or typed in the editor); this " +
                "tool writes the signature only.",
            inputSchema: Schema({
                control: Text("The control's name."),
                event: Text("The event, such as Click.")
            }, ["control", "event"])
        },
        {
            name: "ide_open_source",
            options: { Title: "Open a source file", ReadOnly: true, Idempotent: true },
            description: "Opens a source file of the project in the editor " +
                "and switches to it, such as forms/Form1.js or modules/X.js. " +
                "The tab is the IDE's own, with its undo history.",
            inputSchema: Schema({
                file: Text("The path inside the project, such as forms/Form1.js.")
            }, ["file"])
        },
        {
            name: "ide_get_source",
            options: { Title: "Read the source", ReadOnly: true, Idempotent: true },
            description: "A file's whole text as the IDE has it: an open tab's " +
                "editor with its unsaved edits, or the file on disk when no tab " +
                "holds it. Nothing is opened or switched. Without `file`, the " +
                "active source tab.",
            inputSchema: Schema({
                file: Text("Optional: the path inside the project, such as forms/Form1.js.")
            })
        },
        {
            name: "ide_edit_source",
            options: { Title: "Edit source", Destructive: false },
            description: "Replaces `old_text` with `new_text` in a source file, " +
                "where `old_text` must occur **exactly once** -- quote enough " +
                "of the lines around it to name one place. The file opens in " +
                "its tab and the edit is one step of the editor's undo; " +
                "nothing is written until ide_save. Prefer it to ide_set_source " +
                "for any change that is not the whole file.",
            inputSchema: Schema({
                file: Text("The path inside the project, such as forms/Form1.js."),
                old_text: Text("The exact text to replace, whitespace included."),
                new_text: Text("What goes in its place; empty deletes it.")
            }, ["file", "old_text", "new_text"])
        },
        {
            name: "ide_set_method",
            options: { Title: "Write a method body", Destructive: true, Idempotent: true },
            description: "Replaces the **body** of a method in the active .js " +
                "tab, keeping its signature and the file's indentation. " +
                "`body` is the code inside the braces, without " +
                "`name() {` and without the closing brace. The editor shows " +
                "it at once, the tab becomes dirty, and ide_save writes it. " +
                "Refused, with nothing changed, when the file would not compile.",
            inputSchema: Schema({
                method: Text("The method's name, such as btnSaludar_Click."),
                body: Text("The code that goes inside the method's braces.")
            }, ["method", "body"])
        },
        {
            name: "ide_set_source",
            options: { Title: "Replace a whole file", Destructive: true, Idempotent: true },
            description: "Replaces the **whole** text of the active source " +
                "tab. It is the blunt tool: prefer ide_set_method, which " +
                "keeps the rest of the file. The editor shows it and the tab " +
                "becomes dirty; ide_save writes it. GTK resets the editor's " +
                "undo history on a whole-buffer write.",
            inputSchema: Schema({
                text: Text("The file's complete new source.")
            }, ["text"])
        },
        {
            name: "ide_save",
            options: { Title: "Save", Destructive: false, Idempotent: true },
            description: "Saves the active tab, design or code, through the " +
                "same path the Save button takes. This is the only tool that " +
                "writes what the designer holds to the .form. Refused when the " +
                "file changed on disk meanwhile: the person decides, in the IDE.",
            inputSchema: Schema({})
        },
        {
            name: "ide_check",
            options: { Title: "Check the project", ReadOnly: true, Idempotent: true },
            description: "Runs `bintana check` on the project as it is on " +
                "disk: names, classes and references. Save first -- an " +
                "unsaved control is not in the file yet.",
            inputSchema: Schema({})
        },
        {
            name: "ide_problems",
            options: { Title: "Problems", ReadOnly: true, Idempotent: true },
            description: "What the IDE's Problems panel says, the project " +
                "pass run first: errors and warnings with their file and " +
                "line, from the tabs as they are (saved or not), and the last " +
                "run's errors. Call it after a change, before ide_save.",
            inputSchema: Schema({})
        },
        {
            name: "ide_capture",
            options: { Title: "Look at the form", ReadOnly: true, Idempotent: true },
            description: "The form in the designer as a picture, as the " +
                "person sees it on the canvas. Look at it after placing " +
                "controls.",
            inputSchema: Schema({})
        },
        {
            name: "ide_run",
            options: { Title: "Run the project", Destructive: false },
            description: "Runs the project as F5 does: saves every unsaved " +
                "tab first and **opens the program's window on the person's " +
                "screen**. Waits `wait_ms` (1500 unless told) or until it " +
                "exits, and answers what it printed so far, its exit code if " +
                "it ended, and any error with its place. ide_output reads " +
                "more, ide_stop ends it.",
            inputSchema: Schema({
                wait_ms: { type: "integer", description: "Optional: how long to wait " +
                           "before answering, 0 to 30000." }
            })
        },
        {
            name: "ide_output",
            options: { Title: "Read the output", ReadOnly: true, Idempotent: true },
            description: "What the current or last run printed, from line " +
                "`from` on (0 unless told), whether it is still running, its " +
                "exit code once it ended, and `Next`, the line to read from next.",
            inputSchema: Schema({
                from: { type: "integer", description: "Optional: the first line, " +
                        "as `Next` gave it." }
            })
        },
        {
            name: "ide_stop",
            options: { Title: "Stop the run", Destructive: false },
            description: "Stops the running program, as the Stop button does, " +
                "and answers once it has ended, with what it printed.",
            inputSchema: Schema({})
        }
    ];
}
