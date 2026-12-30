/*
 * Reading a project: its manifest, its sources, and the libraries it names.
 *
 * This is the half of `bta_runtime.c`'s boot that never touches the toolkit,
 * in a file both hosts link. `bintana` uses it to decide what to load before a
 * window exists; the core host uses the same functions to run a console
 * project and to find `tools/check`. One definition, so a library resolves the
 * same way in both and a source order cannot drift.
 */
#include "bta.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The project directory a command-line argument names: the directory itself,
 * or the one a `project.btp` handed over as a file sits in. */
char *bta_project_dir(const char *path)
{
    char *dir = g_canonicalize_filename(path, NULL);

    if (g_file_test(dir, G_FILE_TEST_IS_REGULAR)) {
        char *parent = g_path_get_dirname(dir);

        g_free(dir);
        dir = parent;
    }
    return dir;
}

/*
 * The manifest's path: `project.btp`, the project's one name, and the old
 * `project.json` still read when it is the only one. The fallback is what lets
 * a tree written before the rename run without being touched; the IDE is where
 * one is migrated, and nothing new writes the old name.
 */
char *bta_project_manifest(const char *dir)
{
    char *path = g_build_filename(dir, "project.btp", NULL);

    if (g_file_test(path, G_FILE_TEST_IS_REGULAR))
        return path;

    g_free(path);
    return g_build_filename(dir, "project.json", NULL);
}

/* A string key out of a parsed manifest, or the fallback when it is absent or
 * is not text. */
char *bta_project_string(JSContext *ctx, JSValueConst obj, const char *key,
                         const char *fallback)
{
    JSValue v = JS_GetPropertyStr(ctx, obj, key);
    char   *out;

    if (JS_IsString(v)) {
        const char *s = JS_ToCString(ctx, v);
        out = g_strdup(s);
        JS_FreeCString(ctx, s);
    } else {
        out = g_strdup(fallback);
    }
    JS_FreeValue(ctx, v);
    return out;
}

/*
 * **Every project that runs has an id**, and this is the one door both hosts
 * refuse at, with one sentence. It used to be optional, and the projects that
 * did without it reached the packaging chain -- the installer, the metainfo,
 * the menu entry, `singleInstance` -- and were refused there, late, after the
 * name was in a dozen places. The id is also what the application's own
 * directories are named after (`bta_app_dir`), so asking for it at the start
 * is asking for something the program uses from its first setting.
 *
 * The rule for a present one is the platform's (`g_application_id_is_valid`:
 * reverse-DNS, at least one dot, no element starting with a digit), the same
 * `GtkApplication` and AppStream apply. True when it is good; otherwise the
 * sentence is on stderr and the caller exits 2.
 */
bool bta_project_id_ok(const char *id, const char *manifest)
{
    if (!id || !*id) {
        fprintf(stderr,
                "bintana: %s declares no \"id\". Every application needs one: "
                "its settings and data are kept under it, and its window, menu "
                "entry and package are named after it. Add a reverse-DNS name, "
                "like \"id\": \"io.github.you.App\".\n", manifest);
        return false;
    }
    if (!g_application_id_is_valid(id)) {
        fprintf(stderr,
                "bintana: project.btp id \"%s\" is not an application id "
                "(a reverse-DNS name like org.example.App)\n", id);
        return false;
    }
    return true;
}

/*
 * `<base>/<id>`, created: where an application keeps what is its own --
 * `ConfigDirectory` under the user's config, `DataDirectory` under the user's
 * data. **Named by the id and nothing else**, as a native program or a Flatpak
 * is (`~/.config/<id>`), so two projects that happen to share a name never read
 * each other's settings, and the folder is the one a person looking for the
 * application's files would look for. Free the answer.
 */
char *bta_app_dir(const char *base, const char *id, int mode)
{
    char *dir = g_build_filename(base, id, NULL);
    g_mkdir_with_parents(dir, mode);
    return dir;
}

/*
 * Where `CacheDirectory` is: what the application can throw away and make
 * again -- thumbnails, a downloaded copy, an index. Apart from `DataDirectory`
 * because a backup should skip it and a person short of space may delete it.
 *
 * **On Windows it is not GLib's cache directory.** `g_get_user_cache_dir`
 * answers the Internet Explorer cache there (`...\Microsoft\Windows\INetCache`),
 * which no program's own cache belongs in; the folder is
 * `%LOCALAPPDATA%\<id>\Cache`, inside the application's own, the way Chromium
 * and Electron lay theirs out. Elsewhere `$XDG_CACHE_HOME/<id>`. Not created:
 * the callers do, the main thread with its mode, a `Task` never.
 */
char *bta_app_cache_path(const char *id)
{
#ifdef G_OS_WIN32
    return g_build_filename(g_get_user_data_dir(), id, "Cache", NULL);
#else
    return g_build_filename(g_get_user_cache_dir(), id, NULL);
#endif
}

/*
 * Whether the manifest declares `"main"`: 1 yes, 0 no, -1 when it cannot be
 * read as a JSON object and the full parser should report it.
 *
 * **No QuickJS context, on purpose.** A project that opens a window has to
 * reach the graphical host without starting the language first -- `bintana
 * --theme dark app` execs, it does not parse JavaScript to discover there is
 * no JavaScript to run here. This walks the top-level object of the manifest
 * and looks for a string `"main"`; `uses`, `sources` and the rest are the full
 * parser's, in `run_project` and in `bta_app_new`. A nested `"main"` inside a
 * description is skipped with its value, and an escaped spelling of the key
 * would only mean the graphical host loads -- never a different program.
 */
static const char *project_skip_ws(const char *p)
{
    while (*p && g_ascii_isspace(*p))
        p++;
    return p;
}

/* `p` at the opening quote; the first byte after the closing one, or NULL. */
static const char *project_skip_string(const char *p)
{
    p++;
    while (*p) {
        if (*p == '\\') {
            if (!p[1])
                return NULL;
            p += 2;
        } else if (*p == '"') {
            return p + 1;
        } else {
            p++;
        }
    }
    return NULL;
}

/* A whole object or array, strings and all, starting at its opening bracket. */
static const char *project_skip_compound(const char *p)
{
    int depth = 0;

    while (*p) {
        if (*p == '"') {
            p = project_skip_string(p);
            if (!p)
                return NULL;
            continue;
        }
        if (*p == '{' || *p == '[')
            depth++;
        else if (*p == '}' || *p == ']') {
            depth--;
            if (depth == 0)
                return p + 1;
        }
        p++;
    }
    return NULL;
}

/* A value of any kind; for a literal, the first separator or space ends it. */
static const char *project_skip_value(const char *p)
{
    if (*p == '"')
        return project_skip_string(p);
    if (*p == '{' || *p == '[')
        return project_skip_compound(p);

    while (*p && *p != ',' && *p != '}' && *p != ']' && !g_ascii_isspace(*p))
        p++;
    return p;
}

/* What the top-level object declares, found in one scan so the answers cannot
 * disagree about escaping or a nested object of the same name. */
typedef struct {
    bool main;
    bool startup;
    bool display;
} ProjectKeys;

/* `p` at a JSON value: a display half is `true`, or a non-empty array of file
 * names (`["Chart.js"]`), which is a library whose control is a window
 * project's and whose document half is everybody's. */
static bool project_display_value(const char *p)
{
    if (*p == 't')                       /* JSON's only value starting with t */
        return true;
    if (*p == '[') {
        const char *after = project_skip_ws(p + 1);
        return *after && *after != ']';
    }
    return false;
}

static int project_keys(const char *dir, ProjectKeys *keys)
{
    char *path = bta_project_manifest(dir);
    char *text = bta_read_file(path, NULL);

    g_free(path);
    if (!text)
        return -1;

    const char *p = text;

    if ((guchar)p[0] == 0xEF && (guchar)p[1] == 0xBB && (guchar)p[2] == 0xBF)
        p += 3;
    p = project_skip_ws(p);
    if (*p != '{') {
        g_free(text);
        return -1;
    }

    p++;
    for (;;) {
        p = project_skip_ws(p);
        if (*p == '}')
            break;
        if (*p != '"')
            goto malformed;

        const char *key_at  = p + 1;
        const char *key_end = project_skip_string(p);
        if (!key_end)
            goto malformed;

        size_t key_len = (size_t)(key_end - key_at - 1);
        bool   is_main    = key_len == 4 && !memcmp(key_at, "main", 4);
        bool   is_startup = key_len == 7 && !memcmp(key_at, "startup", 7);
        bool   is_display = key_len == 7 && !memcmp(key_at, "display", 7);

        p = project_skip_ws(key_end);
        if (*p != ':')
            goto malformed;
        p = project_skip_ws(p + 1);

        /* A string is a declaration, the empty one included: `json_str`
         * answers "" and the run then says the function is not there, which
         * is the graphical host's own answer. `null` is not a declaration. */
        if (is_main && *p == '"')
            keys->main = true;
        if (is_startup && *p == '"')
            keys->startup = true;
        if (is_display)
            keys->display = project_display_value(p);

        const char *value = p;

        p = project_skip_value(p);
        if (!p || p == value)   /* a value that is not there at all */
            goto malformed;
        p = project_skip_ws(p);
        if (*p == '}')
            break;
        if (*p != ',')
            goto malformed;
        p++;
    }

    g_free(text);
    return 0;

malformed:
    g_free(text);
    return -1;
}

int bta_project_has_main(const char *dir)
{
    ProjectKeys keys = { false, false, false };

    return project_keys(dir, &keys) < 0 ? -1 : keys.main;
}

/*
 * Whether the manifest declares `"startup"`: 1 yes, 0 no, -1 unreadable. A
 * project with neither this nor `"main"` is a library: it has no window and no
 * console entry, and is loaded by an application with `"uses"`.
 */
int bta_project_has_startup(const char *dir)
{
    ProjectKeys keys = { false, false, false };

    return project_keys(dir, &keys) < 0 ? -1 : keys.startup;
}

/*
 * Whether the library at `dir` has a display half: `"display": true`, or a
 * non-empty list of the files that do. `bintana test` sends such a library to
 * the graphical host, where its controls can be built; one without a display
 * runs in the console host.
 */
int bta_project_has_display(const char *dir)
{
    ProjectKeys keys = { false, false, false };

    return project_keys(dir, &keys) < 0 ? -1 : keys.display;
}

/*
 * ------------------------------------------------------------------ platform
 *
 * **A source file can name a platform in its suffix**: `Foo.windows.js`,
 * `Foo.linux.js`, `Foo.macos.js` are alternatives for the class the logical
 * name `Foo.js` stands for. Only the running build's file is read; the others
 * are not compiled, so they may use what that platform has and this one lacks.
 *
 * A plain `Foo.js` is the common file and the fallback. When a matching
 * `Foo.<host>.js` exists beside it, the specific file wins and the plain one is
 * not loaded. A `sources` or `worker` list may name either spelling: a variant
 * for another platform is dropped, a logical name resolves to the host's
 * variant when there is one, and a list naming both loads the variant once.  An
 * `import` of a path is resolved the same way, and refuses another platform's.
 *
 * The tag is the one `Environment.Platform` answers, decided by the build and
 * not by `uname`; a plain file always loads when the system has no tag.
 */
static const char *const platform_tags[] = {
    "linux", "windows", "macos", NULL
};

/*
 * The tag of a `Foo.<tag>.js` path, or NULL when it has none. `logical` is the
 * basename with `.js` (`Foo.js`), which the caller frees.
 */
static const char *platform_js_tag(const char *path, char **logical)
{
    const char *tag = NULL;

    if (!g_str_has_suffix(path, ".js"))
        return NULL;

    char *base = g_path_get_basename(path);

    if (!g_str_has_suffix(base, ".js")) {
        g_free(base);
        return NULL;
    }

    char *stem = g_strndup(base, strlen(base) - 3);
    char *dot  = strrchr(stem, '.');

    if (dot && dot != stem) {
        const char *candidate = dot + 1;

        for (int i = 0; platform_tags[i]; i++) {
            if (!strcmp(candidate, platform_tags[i])) {
                tag = platform_tags[i];
                break;
            }
        }
    }

    if (tag && logical) {
        *dot = '\0';
        *logical = g_strconcat(stem, ".js", NULL);
    }
    g_free(stem);
    g_free(base);
    return tag;
}

/* The platform a `.js` path names, or NULL. */
const char *bta_js_platform(const char *path)
{
    return platform_js_tag(path, NULL);
}

/* The basename without a platform tag: `Foo.windows.js` answers `Foo.js`,
 * and anything else answers its own basename. Free it. */
char *bta_logical_js_name(const char *path)
{
    char       *logical = NULL;
    const char *tag     = platform_js_tag(path, &logical);

    if (tag)
        return logical;
    return g_path_get_basename(path);
}

/* `<dir>/<stem>.<host>.js` for a `.js` path, or NULL when it is not one. */
static char *platform_variant_path(const char *path, const char *host)
{
    if (!host || !*host || !g_str_has_suffix(path, ".js"))
        return NULL;

    char *dir   = g_path_get_dirname(path);
    char *base  = g_path_get_basename(path);
    char *stem  = g_strndup(base, strlen(base) - 3);
    char *name  = g_strdup_printf("%s.%s.js", stem, host);
    char *out   = g_build_filename(dir, name, NULL);

    g_free(name);
    g_free(stem);
    g_free(base);
    g_free(dir);
    return out;
}

/* What a directory walk collected, less the files this host does not load:
 * another platform's variants, and a plain file a host variant shadows. */
static void filter_collected_sources(GPtrArray *out)
{
    const char *host      = bta_platform();
    bool        have_host = host && *host;

    for (guint i = 0; i < out->len; ) {
        const char *path = g_ptr_array_index(out, i);
        const char *tag  = platform_js_tag(path, NULL);
        bool        keep = true;

        if (tag) {
            keep = have_host && !strcmp(tag, host);
        } else if (have_host && g_str_has_suffix(path, ".js")) {
            char *variant = platform_variant_path(path, host);

            if (variant && g_file_test(variant, G_FILE_TEST_IS_REGULAR))
                keep = false;
            g_free(variant);
        }

        if (keep)
            i++;
        else
            g_ptr_array_remove_index(out, i);
    }
}

/*
 * The file a written path means on this host: `Foo.<host>.js` for `Foo.js` when
 * it is there, and the path itself otherwise.  NULL is another platform's.  One
 * rule for a `sources` list, a `worker` list and an `import`, so one name cannot
 * be two files in one program.  Free it.
 */
char *bta_host_source(const char *path)
{
    const char *host      = bta_platform();
    bool        have_host = host && *host;
    const char *tag       = platform_js_tag(path, NULL);

    if (tag)
        return have_host && !strcmp(tag, host) ? g_strdup(path) : NULL;

    char *variant = have_host ? platform_variant_path(path, host) : NULL;

    if (variant && g_file_test(variant, G_FILE_TEST_IS_REGULAR))
        return variant;
    g_free(variant);
    return g_strdup(path);
}

/* What a `sources` or `worker` list names, resolved for the host and in the
 * same order, duplicates of one resolved path dropped. */
static void resolve_manifest_sources(GPtrArray *out)
{
    GPtrArray  *resolved  = g_ptr_array_new_with_free_func(g_free);
    GHashTable *seen      = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                  g_free, NULL);

    for (guint i = 0; i < out->len; i++) {
        char *chosen = bta_host_source(g_ptr_array_index(out, i));

        if (!chosen)
            continue;
        if (!g_hash_table_contains(seen, chosen)) {
            g_hash_table_add(seen, g_strdup(chosen));
            g_ptr_array_add(resolved, chosen);
        } else {
            g_free(chosen);
        }
    }

    g_hash_table_destroy(seen);
    g_ptr_array_set_size(out, 0);
    for (guint i = 0; i < resolved->len; i++)
        g_ptr_array_add(out, g_strdup(g_ptr_array_index(resolved, i)));
    g_ptr_array_free(resolved, TRUE);
}

/* Every .js under a directory, subdirectories included: a project is allowed to
 * organise its classes in folders, and one that lists no sources still means
 * "all of my code". */
/* `root` is the project directory: its `tests/` is `bintana test`'s and is
 * never loaded by a run, listed or not (see `Test` in rad.js). */
void bta_collect_js(GPtrArray *out, const char *dir, bool root)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d)
        return;

    const char *name;
    while ((name = g_dir_read_name(d))) {
        if (name[0] == '.')
            continue;   /* .git and whatever else a project keeps to itself */
        if (root && g_str_equal(name, "tests"))
            continue;

        char *path = g_build_filename(dir, name, NULL);
        if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
            /* A folder with its own manifest is a project of its own -- the
             * `privileged` helper is one -- and not a folder of this one's
             * sources, at any depth: windows-suite asked only below the first
             * level, and a helper at `helper/` was loaded as a source, its
             * `Main` replacing the application's. */
            char *manifest = g_build_filename(path, "project.btp", NULL);
            bool  project  = g_file_test(manifest, G_FILE_TEST_IS_REGULAR);

            g_free(manifest);
            if (project) {
                g_free(path);
                continue;
            }
            bta_collect_js(out, path, false);
            g_free(path);
        } else if (g_str_has_suffix(name, ".js")) {
            g_ptr_array_add(out, path);
        } else {
            g_free(path);
        }
    }
    g_dir_close(d);
}

/*
 * ------------------------------------------------------------------ libraries
 *
 * `"uses": ["charts"]` in project.btp, and where a library by that name lives.
 *
 * **A library is a directory of `.js` and `.form` files.** No manifest, no
 * version, no dependency of its own: the thing a project is short of is a place
 * for shared *classes*, and a directory of them is the whole of what that takes.
 * Its sources load before the project's, and its forms are indexed with the
 * project's, which is what lets a `.form` say `"type": "Chart"` about a class
 * that is not in the project tree.
 *
 * **Six places, most specific first**, and the reason each is there:
 *
 *   <project>/lib/<name>            the project's own copy, or a private library
 *   $BINTANA_LIB_PATH (colon separated) developing a library outside any tree
 *   ~/.local/share/bintana/lib     installed for one person, without root
 *   <binary>/../lib                 **the source tree**, uninstalled
 *   <binary>/../share/bintana/lib  installed beside the binary
 *   /usr/share/bintana/lib         a distribution's, with the binary elsewhere
 *
 * The two that resolve from the binary are the same relative hop, and that is
 * deliberate: `bin/` and `share/bintana/` move together under `--prefix` and
 * under a packager's DESTDIR, where a path baked in at configure time does not.
 * It is the argument `tools/bintana-ide.in` already makes for the launcher, applied
 * inside the runtime -- and it is what makes `./build/bintana examples/charts` find
 * `lib/charts` in the source tree with nothing configured and nothing installed.
 *
 * The order follows the icon theme's, which this codebase already walks in
 * `tests/icons`: the user's own, then the system's. A library is data, and data
 * is looked up the way the desktop looks up data.
 */
void bta_library_candidates(const char *project, GPtrArray *out)
{
    if (project && *project)
        g_ptr_array_add(out, g_build_filename(project, "lib", NULL));

    const char *env = g_getenv("BINTANA_LIB_PATH");
    if (env && *env) {
        /* `G_SEARCHPATH_SEPARATOR` and not a colon: the variable holds paths,
         * and on Windows a path begins with `C:` -- splitting on the colon
         * there cuts the first one in two. */
        char **parts = g_strsplit(env, G_SEARCHPATH_SEPARATOR_S, -1);
        for (int i = 0; parts[i]; i++)
            if (*parts[i])
                g_ptr_array_add(out, g_strdup(parts[i]));
        g_strfreev(parts);
    }

    g_ptr_array_add(out, g_build_filename(g_get_user_data_dir(), "bintana",
                                          "lib", NULL));

    char *exe = bta_exe_path();
    if (exe) {
        char *bin = g_path_get_dirname(exe);
        char *up  = g_path_get_dirname(bin);

        g_ptr_array_add(out, g_build_filename(up, "lib", NULL));
        g_ptr_array_add(out, g_build_filename(up, "share", "bintana", "lib", NULL));
        g_free(up);
        g_free(bin);
        g_free(exe);
    }
    g_ptr_array_add(out, g_build_filename("/usr", "share", "bintana", "lib", NULL));
}

/* The directory, or NULL with `tried` filled in -- because a library that is not
 * there has to say where it was looked for, or the answer is unactionable. */
char *bta_library_resolve(const char *project, const char *name, GString *tried)
{
    GPtrArray *where = g_ptr_array_new_with_free_func(g_free);
    char      *found = NULL;

    bta_library_candidates(project, where);

    for (guint i = 0; i < where->len && !found; i++) {
        char *path = g_build_filename(g_ptr_array_index(where, i), name, NULL);

        if (g_file_test(path, G_FILE_TEST_IS_DIR))
            found = path;
        else {
            if (tried)
                g_string_append_printf(tried, "\n  %s", path);
            g_free(path);
        }
    }
    g_ptr_array_free(where, TRUE);
    return found;
}

/*
 * What "uses" named, resolved. A name that is not there **stops the program**:
 * a library whose classes half the forms refer to is not something to carry on
 * without, and the failure a moment later would be `unknown widget type 'Chart'`
 * with nothing about a missing library in it.  A name ending in `?` is the
 * exception: it is a capability the project can do without, so a missing one
 * is skipped and a present one is loaded as usual.
 */
/* The library graph, walked once. A library's own `project.btp` may name
 * `uses`; its dependencies load before it, and a name reached twice is loaded
 * once. A cycle is refused rather than walked forever.
 *
 * **Every name is resolved from the project**, at any depth: a name is one
 * library per program. A library's own `uses` used to be resolved from the
 * library's directory, which skips the project's `lib/` -- so a project that
 * carried its own `charts` and used `report` loaded two `charts`, and failed
 * on a redeclaration in a file its author never wrote. */
typedef struct {
    const char *project;
    GPtrArray  *out;
    GHashTable *seen;
    GHashTable *visiting;
    char       *error;      /* the first refusal; the walk stops at it */
} LibWalk;

static void lib_walk(JSContext *ctx, const char *base, const char *name,
                     LibWalk *walk)
{
    if (walk->error)
        return;

    /* A name ending in `?` is optional: a library that is installed is used
     * and one that is not is skipped, so a project can name a capability it
     * works without (a native half, an optional plugin).  The marker is not
     * part of the name. */
    gboolean optional = FALSE;
    char    *bare     = g_strdup(name);
    size_t   length   = bare ? strlen(bare) : 0;

    if (length > 0 && bare[length - 1] == '?') {
        optional = TRUE;
        bare[length - 1] = '\0';
    }

    GString *tried = g_string_new(NULL);
    char    *lib   = bta_library_resolve(base, bare, tried);

    if (!lib) {
        if (!optional)
            walk->error = g_strdup_printf("project.btp uses \"%s\", which is "
                                          "not in any of:%s", bare, tried->str);
        g_free(bare);
        g_string_free(tried, TRUE);
        return;
    }
    g_free(bare);
    g_string_free(tried, TRUE);

    char *canon = g_canonicalize_filename(lib, NULL);
    g_free(lib);

    if (g_hash_table_contains(walk->seen, canon)) {
        g_free(canon);
        return;
    }
    if (g_hash_table_contains(walk->visiting, canon)) {
        walk->error = g_strdup_printf("library \"%s\" is part of a uses cycle "
                                      "(it reaches itself again)", canon);
        g_free(canon);
        return;
    }

    /* Its own manifest may name more libraries. Parsed here rather than
     * through `bta_project_libs`, which would allocate a second list. */
    char *manifest = bta_project_manifest(canon);
    char *text     = NULL;

    if (g_file_test(manifest, G_FILE_TEST_IS_REGULAR))
        text = bta_read_file(manifest, NULL);
    g_free(manifest);

    if (text) {
        JSValue cfg = JS_ParseJSON(ctx, text, strlen(text), "library");

        if (JS_IsException(cfg)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            fprintf(stderr, "bintana: %s's project file is not JSON; loading "
                            "its files by path and ignoring its uses\n", canon);
        } else {
            JSValue arr = JS_GetPropertyStr(ctx, cfg, "uses");

            if (JS_IsArray(arr)) {
                JSValue  lenv = JS_GetPropertyStr(ctx, arr, "length");
                uint32_t n    = 0;

                JS_ToUint32(ctx, &n, lenv);
                JS_FreeValue(ctx, lenv);
                g_hash_table_add(walk->visiting, g_strdup(canon));
                for (uint32_t i = 0; i < n; i++) {
                    JSValue     e    = JS_GetPropertyUint32(ctx, arr, i);
                    const char *dep  = JS_ToCString(ctx, e);

                    if (dep && *dep)
                        lib_walk(ctx, walk->project, dep, walk);
                    JS_FreeCString(ctx, dep);
                    JS_FreeValue(ctx, e);
                }
                g_hash_table_remove(walk->visiting, canon);
            }
            JS_FreeValue(ctx, arr);
            JS_FreeValue(ctx, cfg);
        }
        g_free(text);
    }

    if (!g_hash_table_contains(walk->visiting, canon))
        g_hash_table_add(walk->seen, g_strdup(canon));
    g_ptr_array_add(walk->out, g_strdup(canon));
    g_free(canon);
}

/*
 * The libraries a run of the project at `dir` loads, dependencies first, or
 * NULL with `*error` set (freed by the caller) for a name that is not
 * installed or a cycle.  A name ending in `?` is optional: a missing one is
 * skipped and a present one is loaded as usual. `bta_project_libs` is the run's: it says the sentence
 * and stops the program, since a library half the forms refer to is not
 * something to carry on without. `Runtime.Uses` throws it instead.
 */
GPtrArray *bta_project_libs_or_error(JSContext *ctx, const char *dir,
                                     JSValueConst cfg, char **error)
{
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    JSValue    arr = JS_GetPropertyStr(ctx, cfg, "uses");

    *error = NULL;
    if (!JS_IsArray(arr)) {
        JS_FreeValue(ctx, arr);
        return out;
    }

    LibWalk walk = {
        .project  = dir,
        .out      = out,
        .seen     = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL),
        .visiting = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL),
    };

    JSValue  lenv = JS_GetPropertyStr(ctx, arr, "length");
    uint32_t n    = 0;
    JS_ToUint32(ctx, &n, lenv);
    JS_FreeValue(ctx, lenv);

    for (uint32_t i = 0; i < n; i++) {
        JSValue     e    = JS_GetPropertyUint32(ctx, arr, i);
        const char *name = JS_ToCString(ctx, e);

        if (name && *name)
            lib_walk(ctx, dir, name, &walk);
        JS_FreeCString(ctx, name);
        JS_FreeValue(ctx, e);
    }
    JS_FreeValue(ctx, arr);
    g_hash_table_unref(walk.seen);
    g_hash_table_unref(walk.visiting);
    if (walk.error) {
        g_ptr_array_unref(out);
        *error = walk.error;
        return NULL;
    }
    return out;
}

GPtrArray *bta_project_libs(JSContext *ctx, const char *dir, JSValueConst cfg)
{
    char      *error = NULL;
    GPtrArray *libs  = bta_project_libs_or_error(ctx, dir, cfg, &error);

    if (!libs) {
        fprintf(stderr, "bintana: %s\n", error);
        g_free(error);
        exit(2);
    }
    return libs;
}

/*
 * A library's own `.js`: the order it loads them on the main thread, and the
 * subset a `Task` worker may import.
 *
 * **A library may carry a `project.btp`, and two of its keys are read.**
 * `sources` orders the library's own files; one class needs no order and most
 * libraries will not have the file, but one whose classes extend each other
 * does -- `BarChart extends Chart` sorts the wrong way round by path, which is
 * the same reason a project has `sources` at all. `worker` names the files a
 * worker may import, for a library whose `sources` include a module that
 * extends `Component`; its absence keeps the old answer (the sources list,
 * with scripts skipped), and an empty list says there is no safe subset.
 * Reusing the names is the whole of the mechanism: anybody who has written a
 * project already knows them, and there is no second manifest format to learn
 * or to keep working.
 *
 * Nothing else in that file means anything here: a library is not a project and
 * `bintana <library>` is not a thing to do.
 *
 * One list at a time: NULL when the file is absent, cannot be read, is not
 * JSON, or `key` is not an array -- the caller decides what to fall back to.
 * An **empty array** is a real answer: the library declared no files for that
 * purpose.
 */
/*
 * A path a manifest names, against the directory it lives in -- **and an
 * absolute one as it is.** `g_build_filename(dir, "/abs/x.js")` concatenates:
 * on Linux that is `dir//abs/x.js`, which does not exist either, and on
 * Windows `C:\proj\C:/src/x.js`, which is how a probe that listed the IDE's
 * sources by absolute path failed with `cannot read`. Free the answer.
 */
static char *manifest_path(const char *dir, const char *named)
{
    if (g_path_is_absolute(named))
        return g_strdup(named);
    return g_build_filename(dir, named, NULL);
}

static GPtrArray *library_list(JSContext *ctx, const char *dir, const char *key)
{
    GPtrArray *out  = NULL;
    char      *path = bta_project_manifest(dir);
    char      *text = NULL;

    if (g_file_test(path, G_FILE_TEST_IS_REGULAR))
        text = bta_read_file(path, NULL);
    g_free(path);
    if (!text)
        return NULL;

    JSValue cfg = JS_ParseJSON(ctx, text, strlen(text), "library");

    if (JS_IsException(cfg)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        fprintf(stderr, "bintana: %s's project file is not JSON; loading its "
                        "files by path\n", dir);
    } else {
        JSValue arr = JS_GetPropertyStr(ctx, cfg, key);

        if (JS_IsArray(arr)) {
            JSValue  lenv = JS_GetPropertyStr(ctx, arr, "length");
            uint32_t n    = 0;

            JS_ToUint32(ctx, &n, lenv);
            JS_FreeValue(ctx, lenv);
            out = g_ptr_array_new_with_free_func(g_free);
            for (uint32_t i = 0; i < n; i++) {
                JSValue     e = JS_GetPropertyUint32(ctx, arr, i);
                const char *f = JS_ToCString(ctx, e);

                if (f && *f)
                    g_ptr_array_add(out, manifest_path(dir, f));
                JS_FreeCString(ctx, f);
                JS_FreeValue(ctx, e);
            }
        }
        JS_FreeValue(ctx, arr);
        JS_FreeValue(ctx, cfg);
    }
    g_free(text);
    return out;
}

GPtrArray *bta_library_sources(JSContext *ctx, const char *dir)
{
    GPtrArray *out      = library_list(ctx, dir, "sources");
    bool       declared = out && out->len > 0;

    if (!out)
        out = g_ptr_array_new_with_free_func(g_free);

    if (declared) {
        resolve_manifest_sources(out);
    } else {
        /* No list, an empty one, or a file that would not parse: every `.js`
         * in it for this platform, sorted by path -- the same fallback and the
         * same limit a project has. */
        bta_collect_js(out, dir, true);
        filter_collected_sources(out);
        g_ptr_array_sort_values(out, (GCompareFunc)g_strcmp0);
    }
    return out;
}

GPtrArray *bta_library_worker_sources(JSContext *ctx, const char *dir)
{
    GPtrArray *out = library_list(ctx, dir, "worker");

    if (out && out->len > 0)
        resolve_manifest_sources(out);
    return out;
}

/*
 * The files a project loads, in order.
 *
 * `sources` wins; otherwise every `.js` in the tree, sorted by path, so that at
 * least the ordering is reproducible. Whichever way the project's own were
 * chosen, **a library's sources go in front of them**: a project's class may
 * extend a library's, and never the other way round.
 */
GPtrArray *bta_project_sources(JSContext *ctx, const char *dir,
                               GPtrArray *libs, JSValueConst cfg)
{
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    JSValue    arr = JS_GetPropertyStr(ctx, cfg, "sources");

    if (JS_IsArray(arr)) {
        JSValue lenv = JS_GetPropertyStr(ctx, arr, "length");
        uint32_t n = 0;
        JS_ToUint32(ctx, &n, lenv);
        JS_FreeValue(ctx, lenv);

        for (uint32_t i = 0; i < n; i++) {
            JSValue     e = JS_GetPropertyUint32(ctx, arr, i);
            const char *s = JS_ToCString(ctx, e);
            if (s)
                g_ptr_array_add(out, manifest_path(dir, s));
            JS_FreeCString(ctx, s);
            JS_FreeValue(ctx, e);
        }
    }
    JS_FreeValue(ctx, arr);

    bool declared = out->len > 0;

    if (declared) {
        resolve_manifest_sources(out);
    } else {
        bta_collect_js(out, dir, true);
        filter_collected_sources(out);
        /* By path, so that a project without a "sources" list at least loads
         * the same way twice.  Which is all sorting can promise: a class that
         * extends another has to be loaded after it, and only an explicit list
         * can say so. */
        g_ptr_array_sort_values(out, (GCompareFunc)g_strcmp0);
    }

    GPtrArray *first = g_ptr_array_new_with_free_func(g_free);

    for (guint i = 0; libs && i < libs->len; i++) {
        const char *lib  = g_ptr_array_index(libs, i);
        GPtrArray  *mine = bta_library_sources(ctx, lib);

        for (guint j = 0; j < mine->len; j++)
            g_ptr_array_add(first, g_strdup(g_ptr_array_index(mine, j)));
        g_ptr_array_free(mine, TRUE);
    }
    for (guint i = 0; i < out->len; i++)
        g_ptr_array_add(first, g_strdup(g_ptr_array_index(out, i)));

    g_ptr_array_free(out, TRUE);
    return first;
}

/* ------------------------------------------------ the privileged helpers */

/* `path` is inside the directory `root` -- a helper project may not be the
 * application itself, nor a `..` that climbed out of it.  Lexical, like
 * `Path.Within`: an application's own manifest is not a security boundary, and
 * the OS prompt is. */
bool bta_path_inside(const char *path, const char *root)
{
    size_t n = strlen(root);

#ifdef G_OS_WIN32
    if (g_ascii_strncasecmp(path, root, n))
        return false;
#else
    if (strncmp(path, root, n))
        return false;
#endif
    return path[n] == '/' || path[n] == '\\' ||
           (n && (root[n - 1] == '/' || root[n - 1] == '\\'));
}

/*
 * `"privileged": ["tools/install"]`: the helper projects this application may
 * ask the OS to run elevated.  Resolved once, when the project loads, so
 * `Privilege.Run` compares canonical paths and a `..` cannot name something
 * outside the project.  Both hosts read it here: a `main` may ask too.
 */
GPtrArray *bta_project_privileged(JSContext *ctx, const char *dir,
                                  JSValueConst cfg)
{
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    JSValue    pv  = JS_GetPropertyStr(ctx, cfg, "privileged");

    if (JS_IsUndefined(pv))
        return out;
    if (!JS_IsArray(pv)) {
        fprintf(stderr, "bintana: project.btp privileged is not an array of "
                        "project directories\n");
        goto refused;
    }

    JSValue  lv = JS_GetPropertyStr(ctx, pv, "length");
    uint32_t n  = 0;

    JS_ToUint32(ctx, &n, lv);
    JS_FreeValue(ctx, lv);
    for (uint32_t i = 0; i < n; i++) {
        JSValue     ev  = JS_GetPropertyUint32(ctx, pv, i);
        const char *rel = JS_IsString(ev) ? JS_ToCString(ctx, ev) : NULL;

        if (!rel) {
            JS_FreeValue(ctx, ev);
            fprintf(stderr, "bintana: project.btp privileged entry %u is not "
                            "a path\n", i);
            goto refused;
        }
        char *abs = g_canonicalize_filename(rel, dir);

        JS_FreeCString(ctx, rel);
        JS_FreeValue(ctx, ev);
        if (!bta_path_inside(abs, dir)) {
            fprintf(stderr, "bintana: project.btp privileged entry \"%s\" is "
                            "not a directory inside the project\n", abs);
            g_free(abs);
            goto refused;
        }
        g_ptr_array_add(out, abs);
    }
    JS_FreeValue(ctx, pv);
    return out;

refused:
    JS_FreeValue(ctx, pv);
    g_ptr_array_unref(out);
    return NULL;
}

/* ------------------------------------------- Application's library questions */

/*
 * `Runtime.LibraryPath` and `Runtime.Libraries`, which both hosts
 * install, over the one search `uses` resolves with. With no project named,
 * the running project's `lib/` is the first place. They lived in
 * bta_runtime.c, and the console host answered `LibraryPath` without the
 * running project -- and with `./undefined/lib/...` for an `undefined`
 * project -- and `Libraries()` with an empty list.
 */
JSValue bta_application_library_path(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv)
{
    const char *name = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!name)
        return JS_ThrowTypeError(ctx, "LibraryPath expects (name, [project])");

    const char *project = NULL;
    if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
        project = JS_ToCString(ctx, argv[1]);
        if (!project) {
            JS_FreeCString(ctx, name);
            return JS_EXCEPTION;       /* it threw on the way; that stands */
        }
    }

    BtaApp *app = bta_current_app();
    char   *dir = bta_library_resolve(
        project ? project : (app ? app->dir : NULL), name, NULL);
    JSValue out = JS_NewString(ctx, dir ? dir : "");

    g_free(dir);
    if (project)
        JS_FreeCString(ctx, project);
    JS_FreeCString(ctx, name);
    return out;
}

/*
 * Every library a project could name, out of the same six places.
 *
 * **A directory is a library**, which is exactly what
 * `bta_library_resolve` decides with: anything stricter here -- "it must hold a
 * `.js`" -- would be a second opinion about what a library is, and the two
 * would disagree about some directory on somebody's machine. A name found twice is listed once and means
 * the first one, because that is the one `uses` would load.
 *
 * Sorted, for the reason `Icons` is sorted: whoever asks is about to show them
 * in a list, and the order they came off the disk in is not one. That the list
 * no longer says where each came from is not a loss -- `LibraryPath` answers
 * that for any name, with the same search, which is the point of there being
 * only one.
 */
JSValue bta_application_libraries(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    const char *project = NULL;
    if (argc > 0 && !JS_IsUndefined(argv[0]) && !JS_IsNull(argv[0])) {
        project = JS_ToCString(ctx, argv[0]);
        if (!project)
            return JS_EXCEPTION;       /* it threw on the way; that stands */
    }

    BtaApp    *app   = bta_current_app();
    GPtrArray *where = g_ptr_array_new_with_free_func(g_free);

    bta_library_candidates(project ? project : (app ? app->dir : NULL), where);

    JSValue     out  = JS_NewArray(ctx);
    /* Owning the keys, so the names outlive the `GDir` they were read from. */
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    uint32_t    n    = 0;

    for (guint i = 0; i < where->len; i++) {
        const char *place = g_ptr_array_index(where, i);
        GDir       *dir   = g_dir_open(place, 0, NULL);

        /* A place that is not there is most of them, on most machines. */
        if (!dir)
            continue;

        const char *entry;
        while ((entry = g_dir_read_name(dir))) {
            /* A name beginning with a dot is not one anybody wrote in `uses`. */
            if (*entry == '.' || g_hash_table_contains(seen, entry))
                continue;

            char *path = g_build_filename(place, entry, NULL);
            if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
                g_hash_table_add(seen, g_strdup(entry));
                JS_SetPropertyUint32(ctx, out, n++, JS_NewString(ctx, entry));
            }
            g_free(path);
        }
        g_dir_close(dir);
    }

    g_hash_table_destroy(seen);
    g_ptr_array_free(where, TRUE);
    if (project)
        JS_FreeCString(ctx, project);

    JSValue sort = JS_GetPropertyStr(ctx, out, "sort");
    JSValue r    = JS_Call(ctx, sort, out, 0, NULL);
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, sort);
    return out;
}

/*
 * `Runtime.Uses([project])`: the libraries a run of that project loads,
 * as directories, dependencies first -- the list `uses` resolves to, out of
 * the same walk the run makes, a library's own `uses` included.
 *
 * It exists because `bintana check` and the IDE's palette read a project's
 * `uses` themselves and stopped at the first level, while a run loads the
 * whole graph: a project that names only `report` got `ChartDocument` from
 * `charts` at run time and "not declared" from the check. A second walk in
 * JavaScript would be a second answer; this is the one the run gives.
 *
 * With no project, the running one. A project with no `project.btp`, or no
 * `uses`, answers `[]`; a library that is not installed and a cycle are the
 * run's own sentences, thrown rather than printed.
 */
JSValue bta_application_uses(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    (void)this_val;
    char *dir = NULL;

    if (argc > 0 && !JS_IsUndefined(argv[0]) && !JS_IsNull(argv[0])) {
        const char *path = bta_file_path(ctx, argv[0], "Runtime.Uses");
        if (!path)
            return JS_EXCEPTION;
        dir = bta_project_dir(path);
        JS_FreeCString(ctx, path);
    } else {
        BtaApp *app = bta_current_app();
        if (!app || !app->dir)
            return JS_ThrowTypeError(ctx, "Runtime.Uses() needs a project "
                                          "when no project is running");
        dir = g_strdup(app->dir);
    }

    char *manifest = bta_project_manifest(dir);
    char *text     = g_file_test(manifest, G_FILE_TEST_IS_REGULAR)
                   ? bta_read_file(manifest, NULL) : NULL;
    g_free(manifest);
    if (!text) {
        g_free(dir);
        return JS_NewArray(ctx);
    }

    JSValue cfg = JS_ParseJSON(ctx, text, strlen(text), "project.btp");
    g_free(text);
    if (JS_IsException(cfg)) {
        g_free(dir);
        return JS_EXCEPTION;
    }

    char      *error = NULL;
    GPtrArray *libs  = bta_project_libs_or_error(ctx, dir, cfg, &error);
    JS_FreeValue(ctx, cfg);
    g_free(dir);
    if (!libs) {
        JSValue e = bta_throw_text(ctx, "Runtime.Uses: %s", error);
        g_free(error);
        return e;
    }

    JSValue out = JS_NewArray(ctx);
    for (guint i = 0; i < libs->len; i++)
        JS_SetPropertyUint32(ctx, out, i, JS_NewString(ctx, libs->pdata[i]));
    g_ptr_array_unref(libs);
    return out;
}

/* A library's parsed project.btp, or JS_UNDEFINED when it has none or it is
 * not JSON (the walk reports that one). */
static JSValue library_manifest(JSContext *ctx, const char *dir)
{
    char *manifest = bta_project_manifest(dir);
    char *text     = g_file_test(manifest, G_FILE_TEST_IS_REGULAR)
                   ? bta_read_file(manifest, NULL) : NULL;

    g_free(manifest);
    if (!text)
        return JS_UNDEFINED;

    JSValue cfg = JS_ParseJSON(ctx, text, strlen(text), "library");
    g_free(text);
    if (JS_IsException(cfg)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return JS_UNDEFINED;
    }
    return cfg;
}

/*
 * The files of the library at `dir` that need a display: `"display"` as a
 * list of file names, for a library whose document half is everybody's and
 * whose control is a window project's (`charts`: `["Chart.js"]`). The
 * console host loads the rest and skips these. Empty when there is no list.
 */
GPtrArray *bta_library_display_files(JSContext *ctx, const char *dir)
{
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    JSValue    cfg = library_manifest(ctx, dir);
    JSValue    v   = JS_IsObject(cfg) ? JS_GetPropertyStr(ctx, cfg, "display")
                                       : JS_UNDEFINED;

    if (JS_IsArray(v)) {
        JSValue  lenv = JS_GetPropertyStr(ctx, v, "length");
        uint32_t n    = 0;

        JS_ToUint32(ctx, &n, lenv);
        JS_FreeValue(ctx, lenv);
        for (uint32_t i = 0; i < n; i++) {
            JSValue     e = JS_GetPropertyUint32(ctx, v, i);
            const char *s = JS_IsString(e) ? JS_ToCString(ctx, e) : NULL;

            if (s && *s)
                g_ptr_array_add(out, g_strdup(s));
            JS_FreeCString(ctx, s);
            JS_FreeValue(ctx, e);
        }
    }
    JS_FreeValue(ctx, v);
    JS_FreeValue(ctx, cfg);
    return out;
}

/*
 * Whether the library at `dir` declares `"display": true` in its own
 * `project.btp`: its classes are controls or forms, so it is a window
 * project's and a `main` has no use for it. The console host refuses such a
 * library by name before evaluating a line of it. It used to wait for the
 * load to fail and read the `ReferenceError` -- a guess about the message,
 * where this is what the library says about itself.
 */
bool bta_library_needs_display(JSContext *ctx, const char *dir)
{
    JSValue cfg     = library_manifest(ctx, dir);
    JSValue v       = JS_IsObject(cfg) ? JS_GetPropertyStr(ctx, cfg, "display")
                                       : JS_UNDEFINED;
    bool    display = JS_IsBool(v) && JS_ToBool(ctx, v);

    JS_FreeValue(ctx, v);
    JS_FreeValue(ctx, cfg);
    return display;
}
