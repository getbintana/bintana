/*
 * Installing the open project as a user application.
 *
 * A user application is one menu entry: a `.desktop` file in the directory
 * `Desktop.Entries.Directory` names on Linux, a `.lnk` in the Start Menu folder
 * `Desktop.Shortcut.Directory` names on Windows.  The runtime reads and writes
 * both formats -- `docs/llm/library.md`.  `Apps` is where the decisions that
 * are not the format's live: **what the entry says**, **where it points**, and
 * **how it is found again** -- for the IDE's *Install as user application…* and
 * the list it shows, and for `bintana apps` in a terminal.  One answer for all
 * of them, because an entry the IDE calls its own and the command line does not
 * is one a person can remove from neither.
 *
 * **Why `X-Bintana-Project` rather than the file name.**  An installed
 * application has to be recognisable as *this* project's in order to be offered
 * for update or removal, and the id is a slug of the name a person typed -- one
 * rename and the old entry would look like somebody else's.  The key is the
 * project's absolute path, which is what the entry really points at; the scan
 * is over the entries the user has, and an entry without it is not ours to
 * touch.
 *
 * **Why `Application.Executable` and not the word `bintana`.**  The runtime the
 * IDE is running on is the one that can open this project -- which under a build
 * tree is `./build/bintana`, a path no `PATH` search will find.  It is written
 * quoted by `Desktop.Entries.ExecLine`, so a path with a space in it is one
 * argument and not two.
 *
 * **The window's identity is the project's id, and that is what makes
 * `StartupWMClass` writable here.**  A project that declares an id is classed
 * by it -- the runtime hands it to `GtkApplication` and to the program name --
 * so the entry carries the same string and a dock groups the running window
 * under this entry.  A project without an id gets no `StartupWMClass`, which is
 * the honest answer: its window is `bintana`'s, and claiming otherwise would be
 * an entry that matches nothing.
 *
 * That is also why the entry is installed under the project's id when there is
 * one: the file name and the window's class are then the same name, which is
 * what the desktop entry specification means by an application id.
 */
"use strict";

export class Apps {

    /* Windows installs a Start Menu `.lnk`; Linux a `.desktop` entry.  The
     * rest of this module is the same three decisions over either shape. */
    /**
     * whether this is the Windows half: a Start Menu `.lnk` and an `.ico`
     */
    static isWindows() {
        return Environment.OS === "Windows";
    }

    /*
     * The id an entry is installed under when the project declares none: the
     * file's name without `.desktop`, made of a slug of the name it was given.
     *
     * Letters, digits, `-`, `_` and `.` are what the specification allows and
     * what the runtime checks, so everything else becomes a dash -- and a name
     * that was all punctuation falls back to a word rather than installing a
     * `.desktop` with no name at all.
     *
     * A project that *does* declare an id installs under `<id>.devel` --
     * see `entryId`.
     */
    /**
     * the id for a name -- letters, digits, `-`, `_` and `.` -- made from what was typed
     */
    static IdFor(name) {
        let slug = new Regex(/[^a-z0-9._-]+/).Replace(String(name || "").toLowerCase(), "-");
        slug = new Regex(/-+/).Replace(slug, "-");
        slug = new Regex(/^[-.]+|[-.]+$/).Replace(slug, "");

        return slug || "bintana-app";
    }

    /*
     * The name the entry is installed under: `<id>.devel` for a project that
     * declares an id, a slug of the name otherwise.
     *
     * **Not `<id>` itself**, which it was: a desktop file's name is its
     * desktop-file id, and `<id>.desktop` is exactly what a Flatpak of the same
     * application exports -- a user-level entry of that name takes precedence,
     * so installing from the IDE hid the packaged application from the menu
     * and the menu launched the source tree instead. `.devel` is the suffix
     * GNOME's own development builds use. The window's class is still the id
     * (`StartupWMClass`), which is a different key and what the dock matches.
     */
    /**
     * the name an entry is installed under: `<id>.devel`, or a slug of the name
     */
    static EntryId(appId, name) {
        return appId ? `${appId}.devel` : Apps.IdFor(name);
    }

    /*
     * The entry, as the platform's installer takes it: a `.desktop` shape on
     * Linux, and a target plus an argv array on Windows.
     *
     * The two optional keys are left out when they were left empty rather than
     * written with nothing in them: a `Comment=` of `""` is a menu tooltip that
     * is an empty box, which is worse than no tooltip.
     */
    /**
     * the entry as the platform's installer takes it: a `.desktop` shape, or a target and an argv
     */
    static Entry(project, fields) {
        if (Apps.isWindows()) {
            const entry = {
                Name:       fields.Name,
                Project:    project,
                Target:     Application.Executable,
                Arguments:  [project],
                AppId:      fields.AppId || "",
            };

            if (fields.Comment) entry.Description = fields.Comment;
            if (fields.Icon)    entry.Icon        = fields.Icon;
            return entry;
        }

        const entry = {
            Type:               "Application",
            Name:               fields.Name,
            Exec:               Desktop.Entries.ExecLine([Application.Executable, project]),
            Terminal:           "false",
            "X-Bintana-Project": project,
        };

        if (fields.Comment) entry.Comment = fields.Comment;
        if (fields.Icon)    entry.Icon    = fields.Icon;

        /* The class the running window really has, which is the project's id
         * when it declares one. Written only then: an entry claiming a class
         * nothing will ever have is worse than no claim, because the dock goes
         * on showing a generic icon with the entry looking correct. */
        if (fields.AppId) entry.StartupWMClass = fields.AppId;

        return { "Desktop Entry": entry };
    }

    /*
     * The installed entry that points at this project, or `null`.
     *
     * Walking the ids rather than asking for a path: the user may have renamed
     * the project or edited the entry by hand, and what says an entry is ours
     * is the path it carries, not the name it was installed under.
     */
    /**
     * the entry that points at this project, or `null`
     */
    static Installed(project) {
        if (Apps.isWindows()) {
            for (const id of Desktop.Shortcut.Installed()) {
                const held = Desktop.Shortcut.Read(id);
                if (held && held.Project === project)
                    return { Id: id, Entry: held };
            }
            return null;
        }

        for (const id of Desktop.Entries.Installed()) {
            const data = Desktop.Entries.Read(id);
            const held = data && data["Desktop Entry"];
            if (held && held["X-Bintana-Project"] === project)
                return { Id: id, Entry: held };
        }
        return null;
    }

    /*
     * Every entry this user has that the IDE installed, sorted by the name the
     * menu shows.
     *
     * The marker is what makes an entry ours: `X-Bintana-Project` on Linux,
     * `Project` on Windows. Everything else in the folder is somebody else's --
     * a packaged application exports its own `.desktop` there -- and is neither
     * listed nor removed from this dialog. The name falls back to the id so an
     * entry written by hand without one is still reachable.
     */
    /**
     * every entry this user has that the IDE installed, sorted by the name the menu shows
     */
    static List() {
        const out = [];

        if (Apps.isWindows()) {
            for (const id of Desktop.Shortcut.Installed()) {
                const held = Desktop.Shortcut.Read(id);
                if (held && held.Project)
                    out.push({ Id: id, Name: held.Name || id,
                               Project: held.Project, Entry: held });
            }
        } else {
            for (const id of Desktop.Entries.Installed()) {
                const data = Desktop.Entries.Read(id);
                const held = data && data["Desktop Entry"];
                const project = held && held["X-Bintana-Project"];

                if (project)
                    out.push({ Id: id, Name: held.Name || id,
                               Project: project, Entry: held });
            }
        }

        out.sort((a, b) => Locale.Compare(a.Name, b.Name));
        return out;
    }

    /*
     * The files one entry installed.
     *
     * A menu entry is one file, and on Windows the `.ico` this library made for
     * it beside the shortcut when the project's icon was a PNG. Nothing else is
     * copied: the application runs from its project, so removing the entry
     * leaves the project alone -- and an entry whose project was deleted is one
     * pointing at nothing, which is what the removal dialog says.
     */
    /**
     * the files one entry installed: its entry, and the `.ico` on Windows
     */
    static Files(id) {
        const out = [];

        if (Apps.isWindows()) {
            const lnk = Path.Join(Desktop.Shortcut.Directory, `${id}.lnk`);
            if (File.Exists(lnk)) out.push(lnk);

            const held = Desktop.Shortcut.Read(id);
            const icon = held && held.Icon;

            /* Only the `.ico` in this library's own folder: the icon field may
             * also be a project's own drawing or a theme name, and neither is a
             * file an install wrote. */
            if (icon && icon.startsWith(Path.Join(Application.ConfigDirectory,
                                                  "shortcuts")) &&
                File.Exists(icon))
                out.push(icon);
        } else {
            const path = Path.Join(Desktop.Entries.Directory, `${id}.desktop`);
            if (File.Exists(path)) out.push(path);
        }

        return out;
    }

    /*
     * What an uninstall leaves: the application's own folders, named by its id
     * (`Application.ConfigDirectory`, `DataDirectory`, `CacheDirectory` as the
     * application saw them). **Removing the entry never touches them** -- they
     * hold what the person made with it, and the same id installed again finds
     * them -- so the most the removal does is say where they are.
     *
     * An entry the IDE installed is `<id>.devel` (`EntryId`), which is how the
     * application's id is found with no project to read: the project may be the
     * thing that was deleted. An entry under a slug of the name belongs to a
     * project without an id, which had no folders of its own.
     */
    /**
     * the folders an uninstall leaves behind: the application's config, data and cache, those that exist
     */
    static Kept(id) {
        if (!String(id).endsWith(".devel")) return [];
        const appId = String(id).slice(0, -".devel".length);

        const dirs = [Path.Join(Desktop.ConfigDirectory, appId),
                      Path.Join(Desktop.DataDirectory, appId)];
        /* On Windows the cache is `<data>\<id>\Cache`, inside the one above;
         * `Desktop.CacheDirectory` there is the browser's. */
        if (!Apps.isWindows())
            dirs.push(Path.Join(Desktop.CacheDirectory, appId));

        const out = [];
        for (const dir of dirs)
            if (!out.includes(dir) && File.IsDir(dir)) out.push(dir);
        return out;
    }

    /*
     * Installs, replacing an entry that is already this project's under another
     * id -- which is what a rename produces, and leaving the old one behind
     * would offer the same application in the menu twice.
     */
    /**
     * writes the entry, replacing this project's old one under another id; answers its path
     */
    static Install(project, fields) {
        const id  = Apps.EntryId(fields.AppId, fields.Name);
        const was = Apps.Installed(project);

        if (Apps.isWindows()) {
            if (was && was.Id !== id)
                Apps.Uninstall(was.Id);

            const entry = Apps.Entry(project, fields);
            entry.Icon  = Apps.windowsIcon(entry.Icon, id);
            return Desktop.Shortcut.Install(id, entry);
        }

        if (was && was.Id !== id)
            Desktop.Entries.Uninstall(was.Id);

        return Desktop.Entries.Install(id, Apps.Entry(project, fields));
    }

    /**
     * removes the entry, answering whether there was one
     */
    static Uninstall(id) {
        if (!Apps.isWindows())
            return Desktop.Entries.Uninstall(id);

        const held = Desktop.Shortcut.Read(id);
        const icon = held && held.Icon;
        const out  = Desktop.Shortcut.Uninstall(id);

        /* Only the `.ico` this module made, in its own folder: a project's
         * own drawing is the project's file. */
        if (icon && icon.startsWith(Path.Join(Application.ConfigDirectory,
                                              "shortcuts"))) {
            try {
                if (File.Exists(icon)) File.Delete(icon);
            } catch (e) {
                /* A leftover icon is smaller than a failure to uninstall. */
            }
        }
        return out;
    }

    /*
     * The icon a `.lnk` can wear: `.ico`, or an executable/dll.  A project's
     * PNG is wrapped as an ICO in the shortcut folder; an SVG or a theme name
     * has no file Windows can point at, so the target's own icon is left.
     */
    /**
     * the icon a `.lnk` can wear: `.ico`, `.exe` or `.dll`, a PNG wrapped as an `.ico`
     */
    static windowsIcon(icon, id) {
        if (!icon || !File.Exists(icon))
            return "";

        const ext = Path.Extension(icon).toLowerCase();
        if (ext === "ico" || ext === "exe" || ext === "dll")
            return icon;
        if (ext !== "png")
            return "";

        try {
            /* Not the Start Menu: the shortcut folder is a menu, and an `.ico`
             * beside the `.lnk` is a second, unexplained file in it. */
            const dir = Path.Join(Application.ConfigDirectory, "shortcuts");
            Directory.Make(dir);
            const out = Path.Join(dir, `${id}.ico`);
            File.SaveBytes(out, Nsis.Ico(icon));
            return out;
        } catch (e) {
            return "";
        }
    }

    /*
     * What the icon field starts on: the project's own drawing when it ships
     * one, and otherwise a name from the desktop's theme.
     *
     * **A project's icon is written as an absolute path and not as a name.**
     * `<project>/icons` is on the runtime's search path -- that is how a form
     * draws it -- but the desktop drawing a menu is another process and knows
     * nothing about this project's directory; the specification allows an
     * absolute path for `Icon`, and GIO resolves it to a file icon (measured
     * with `GDesktopAppInfo`).  A theme name stays a name, because it is one
     * every desktop has.
     */
    /**
     * what the icon field starts on: the project's own drawing, or a theme name
     */
    static DefaultIcon(project, id) {
        /* **Which drawing is the application's is `lib/package`'s answer**,
         * the one a package ships: `icons/<id>.svg` or `.png`, or the only
         * drawing there that is not a control's `-symbolic` glyph.  This used
         * to take the alphabetically first file in `icons/`, which in a project
         * with glyphs of its own is a glyph. */
        const own = Package.iconOf(project, id || "");
        if (own.Path) return own.Path;
        return Application.HasIcon("application-x-executable")
                   ? "application-x-executable" : "";
    }
}
