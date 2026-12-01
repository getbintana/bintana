/*
 * bintana -- the Bintana runtime.
 *
 *   bintana [run] <project-dir> [args...]
 *   bintana test  [--json] <project-dir> [filter]
 *   bintana check [--json] [--strict] <project-dir>
 */
#include "bta.h"

#include <locale.h>
#include <stdio.h>
#include <string.h>

#ifdef G_OS_WIN32
#include <windows.h>
#endif

/*
 * **The graphical host on Windows has no console when a shortcut starts it.**
 * Its stdout is then an invalid handle, and a `--version` or `--help` would be
 * a sentence nobody sees.  A GUI process started from a terminal or a pipe
 * (`Exec`, the suite) still has a handle with a type, and there the text goes
 * where it always did; only the no-handle case opens the message box.
 */
static void say_text(const char *text, bool error)
{
#ifdef G_OS_WIN32
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    bool   out_ok = out && out != INVALID_HANDLE_VALUE &&
                    GetFileType(out) != FILE_TYPE_UNKNOWN;
    bool   err_ok = err && err != INVALID_HANDLE_VALUE &&
                    GetFileType(err) != FILE_TYPE_UNKNOWN;

    /* One valid handle is enough: `Exec` can merge stderr into a stdout pipe
     * and leave the other invalid, and a message box there would block the
     * caller instead of answering with the child's status. */
    if (!out_ok && !err_ok) {
        wchar_t *wide = g_utf8_to_utf16(text, -1, NULL, NULL, NULL);

        if (wide) {
            MessageBoxW(NULL, wide, L"Bintana",
                        MB_OK | (error ? MB_ICONERROR : MB_ICONINFORMATION));
            g_free(wide);
            return;
        }
    }
    FILE *to;

    if (error && err_ok)
        to = stderr;
    else if (out_ok)
        to = stdout;
    else
        to = stderr;      /* only `err_ok` can be true here */
    fputs(text, to);
    fflush(to);
#else
    fputs(text, error ? stderr : stdout);
    fflush(error ? stderr : stdout);
#endif
}

static void usage(bool error)
{
    GString *text = g_string_new(
        "usage: bintana [run] <project-dir|project.btp> [args...]\n"
        "       bintana test [--json] <project-dir|project.btp> [filter]\n"
        "       bintana check [--json] [--strict] [--components <file>] [--fix] <project-dir|project.btp>\n"
        "\n"
        "Runs the Bintana project in <project-dir>: evaluates its .js\n"
        "sources, then instantiates and shows the startup form named in\n"
        "project.btp.  A project that declares \"main\" instead calls that\n"
        "function and opens no display at all.  A project.btp file may be\n"
        "given instead of the directory it sits in.  Anything after the\n"
        "project is handed to the project as Application.Arguments.\n"
        "\n"
        "  --version print the runtime's own release and exit.  An\n"
        "            application's version is Application.Version, and the\n"
        "            protocol a plugin speaks is BTA_PLUGIN_ABI.\n"
        "  --parts   say which of the runtime's parts (media) are installed\n"
        "            beside it, where, or why not, and exit.\n"
        "  --debug   stop and wait for a debugger before the project runs.\n"
        "            Events go out on descriptor 3 and commands come in on\n"
        "            stdin; the IDE is what speaks it.\n"
        "  --strict  a control refuses a property its class does not have,\n"
        "            so a misspelt name throws where it is written instead\n"
        "            of doing nothing forever.  For development: an\n"
        "            application that keeps state on a control will throw.\n"
        "  --profile <file>  write a Sysprof capture of the runtime's own\n"
        "            marks to <file>, with no Sysprof installed.  Running\n"
        "            under `sysprof-cli` or the Sysprof application instead\n"
        "            needs no flag and carries the samples too.\n"
        "  --form <Class>  open that form instead of project.btp's\n"
        "            \"startup\", and as an instance of its own even if the\n"
        "            project is single-instance.  How one dialog is looked\n"
        "            at without walking the program to it.\n"
        "  --text-scale <factor>  text as the desktop's Large Text makes\n"
        "            it: 1.25, 1.5, 2.  Between 0.5 and 4.\n"
        "  --theme dark|light  the theme's dark or light variant.\n"
        "  --rtl     lay out right to left, as an Arabic or Hebrew\n"
        "            desktop would.\n"
        "\n"
        "`bintana test` runs the project's tests/*Test.js instead: each\n"
        "file a class extending Test, each method named test... one test.\n"
        "Only the tests whose Class.method contains <filter> run.  It ends\n"
        "0 when every test passed and 1 when one did not.\n"
        "  --json    one JSON line per test, and one at the end.\n");
#ifdef G_OS_WIN32
    g_string_append(text,
        "  --register-event-source  register the `Bintana` source in the\n"
        "            Application log, with this executable as its message\n"
        "            file, so the viewer describes the events.  Needs an\n"
        "            elevated prompt; writing works without it, with the\n"
        "            data but no description.\n");
#endif
    say_text(text->str, error);
    g_string_free(text, TRUE);
}

/*
 * Where the installed `tools/check` project lives.
 *
 * It moves with the binary, like `lib/` and the IDE: `bin/` and `share/bintana/`
 * are the same hop under a `--prefix` or a packager's DESTDIR. The source tree
 * is the same hop one level up (`build/../tools/check`), which is what makes
 * `./build/bintana check …` work with nothing installed. `/usr/share` is the
 * distribution's fallback, as the library search has.
 */
static char *check_tool_dir(void)
{
    char *exe = bta_exe_path();
    char *bin, *up;
    GPtrArray *tried = g_ptr_array_new_with_free_func(g_free);

    if (exe) {
        bin = g_path_get_dirname(exe);
        up  = g_path_get_dirname(bin);
        g_ptr_array_add(tried, g_build_filename(up, "tools", "check", NULL));
        g_ptr_array_add(tried, g_build_filename(up, "share", "bintana",
                                                "tools", "check", NULL));
        g_free(bin);
        g_free(up);
        g_free(exe);
    }
    g_ptr_array_add(tried, g_build_filename("/usr", "share", "bintana",
                                            "tools", "check", NULL));

    for (guint i = 0; i < tried->len; i++) {
        const char *dir = tried->pdata[i];

        if (g_file_test(dir, G_FILE_TEST_IS_DIR)) {
            char *found = g_strdup(dir);

            g_ptr_array_unref(tried);
            return found;
        }
    }
    g_ptr_array_unref(tried);
    return NULL;
}

/*
 * `bintana check [--json] [--strict] [--components <file>] [--fix] <project>`: run
 * `tools/check`, a console project over `lib/check`. The target is made
 * absolute here because the tool runs with its own directory as
 * `Application.Directory`; `--strict` is the check's own (warnings fail) and not
 * the runtime's control-property strictness. `--components` is the IDE's map of
 * a project component's events, passed to the child because the child cannot
 * ask the IDE's `Classes`. `--fix` applies the unambiguous accessibility
 * repairs and then reports what is left.
 */
static int run_check(int argc, char **argv)
{
    const char *target = NULL;
    const char *components = NULL;
    bool        json = false, strict = false, fix = false;

    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--json")) {
            json = true;
        } else if (!strcmp(argv[i], "--strict")) {
            strict = true;
        } else if (!strcmp(argv[i], "--fix")) {
            fix = true;
        } else if (!strcmp(argv[i], "--components")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "bintana check: --components needs a file\n");
                usage(true);
                return 2;
            }
            components = argv[++i];
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            usage(false);
            return 0;
        } else if (argv[i][0] == '-' || target) {
            fprintf(stderr, "bintana check: unexpected '%s'\n", argv[i]);
            usage(true);
            return 2;
        } else {
            target = argv[i];
        }
    }

    if (!target) {
        usage(true);
        return 2;
    }
    char *root = NULL;
    if (g_file_test(target, G_FILE_TEST_IS_DIR)) {
        root = g_canonicalize_filename(target, NULL);
    } else if (g_file_test(target, G_FILE_TEST_IS_REGULAR) &&
               (g_str_has_suffix(target, ".btp") || g_str_has_suffix(target, ".json"))) {
        char *file = g_canonicalize_filename(target, NULL);

        root = g_path_get_dirname(file);
        g_free(file);
    } else {
        fprintf(stderr, "bintana check: '%s' is not a project directory or a .btp file\n",
                target);
        return 2;
    }

    char *tool = check_tool_dir();
    if (!tool) {
        fprintf(stderr, "bintana check: cannot find tools/check beside the "
                        "runtime -- is this an installed build?\n");
        g_free(root);
        return 2;
    }

    GPtrArray *args = g_ptr_array_new_with_free_func(g_free);

    g_ptr_array_add(args, root);
    if (json)
        g_ptr_array_add(args, g_strdup("--json"));
    if (strict)
        g_ptr_array_add(args, g_strdup("--strict"));
    if (fix)
        g_ptr_array_add(args, g_strdup("--fix"));
    if (components) {
        g_ptr_array_add(args, g_strdup("--components"));
        g_ptr_array_add(args, g_canonicalize_filename(components, NULL));
    }
    g_ptr_array_add(args, NULL);

    BtaApp *app = bta_app_new(tool, false);
    if (!app) {
        g_ptr_array_unref(args);
        g_free(tool);
        return 2;
    }
    app->args = (char **)args->pdata;

    char *fake_argv[] = { argv[0], NULL };
    int   rc = bta_app_run(app, 1, fake_argv);

    bta_app_free(app);
    bta_profile_finish();
    g_ptr_array_unref(args);   /* holds owned copies, unlike the run's */
    g_free(tool);
    return rc;
}

/*
 * The helper's `--out`: a Windows helper is the GUI host `bintana-gui.exe`,
 * which has no console for `Console.WriteLine`, so the launcher hands it a file and this
 * makes that file its stdout and stderr.  Binary, because the lines are UTF-8
 * and a CRLF translation would add a byte nobody wrote.
 */
static bool privileged_redirect(const char *path)
{
#ifdef G_OS_WIN32
    wchar_t *wide = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
    bool     ok   = false;

    if (wide) {
        ok = _wfreopen(wide, L"wb", stdout) != NULL;
        if (ok) {
            _wfreopen(wide, L"ab", stderr);
            setvbuf(stdout, NULL, _IONBF, 0);
            setvbuf(stderr, NULL, _IONBF, 0);
        }
        g_free(wide);
    }
    return ok;
#else
    if (!freopen(path, "wb", stdout))
        return false;
    freopen(path, "ab", stderr);
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    return true;
#endif
}

int main(int argc, char **argv)
{
    /*
     * The desktop's locale, asked for before anything writes a number a person
     * will read.
     *
     * GTK calls this itself, which is why nothing needed it until now -- and why
     * a **console** project got the C locale instead, spelling `Locale.Date` as
     * `08/31/26` with English month names on a Spanish desktop.  One line here
     * and the two branches agree; GTK calling it again is harmless.
     *
     * Nothing that produces *machine* text depends on the C locale being in
     * force: the CSS the widgets write goes through `g_ascii_formatd`, and the
     * Plural-Forms header is parsed a digit at a time, both for exactly this
     * reason.  See the note above `Locale.Number` in bta_locale.c.
     */
    setlocale(LC_ALL, "");
#ifdef G_OS_WIN32
    /*
     * **UCRT's `setlocale(LC_ALL, "")` ignores `LC_ALL`/`LANG`.**  A child
     * started with `LC_ALL=C` -- the one locale every POSIX machine has, and
     * what a script or a test uses to pin machine-readable text -- kept the
     * user's Spanish separators and two-digit date under Windows.  Honour the
     * two spellings this platform can actually mean; anything else stays the
     * desktop's, which is what `""` already does.
     */
    const char *lc_all = g_getenv("LC_ALL");
    const char *lang   = g_getenv("LANG");
    const char *want   = (lc_all && *lc_all) ? lc_all : lang;

    if (want && (!g_ascii_strcasecmp(want, "C") ||
                 !g_ascii_strcasecmp(want, "POSIX")))
        setlocale(LC_ALL, "C");
#endif

    /*
     * The console host marks the environment before it execs this one
     * (bta_headless.c), and refuses to dispatch again while the mark is set:
     * that is how a "graphical host" that is really `bintana` again stops
     * instead of looping. Arriving here means the dispatch worked, so the mark
     * goes -- or a project this host runs, or the IDE, starting `bintana`
     * with `Exec` would be refused for a loop that is not there.
     */
    g_unsetenv("BINTANA_DISPATCHED");

#ifdef G_OS_WIN32
    /*
     * And the console's own code page, which is not UTF-8 by default: without
     * this every line this program prints -- `Console`, `Logger`, a traceback --
     * reaches a Windows terminal as mojibake, and the suite's output is
     * unreadable in exactly the place it exists to be read from.
     */
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    /*
     * **The desktop's own title bar, as on Linux.** GTK4 draws every decorated
     * window's title bar and frame itself on Windows unless `GTK_CSD` is "0"
     * (`gtk_window_should_use_csd` in gtkwindow.c) -- the opposite of its X11
     * default -- so an application came up wearing a GNOME header bar, without
     * the system's colours, snap layouts or window menu. Asked for here, before
     * the first window exists, because GTK reads it as each one is made; and
     * only when unset, so `GTK_CSD=1` still gets GTK's own.
     */
    g_setenv("GTK_CSD", "0", FALSE);
#endif

#ifdef G_OS_WIN32
    if (argc > 1 && !strcmp(argv[1], "--elevate"))
        return bta_privilege_elevate(argc, argv);
#else
    if (argc > 1 && !strcmp(argv[1], "--elevate")) {
        fputs("bintana: --elevate is Windows'\n", stderr);
        return 2;
    }
#endif

    /* A word of its own, before the project/options parser: none of those
     * options belongs to the check's run, and the target is not this process's
     * project. */
#ifdef G_OS_WIN32
    if (argc > 1 && !strcmp(argv[1], "--register-event-source")) {
        if (bta_eventlog_register()) {
            say_text("bintana: the Bintana event source is registered\n", false);
            return 0;
        }
        char *why = g_strdup_printf("bintana: %s\n", bta_platform_log_why());
        say_text(why, true);
        g_free(why);
        return 1;
    }
#else
    if (argc > 1 && !strcmp(argv[1], "--register-event-source")) {
        fputs("bintana: the event log is Windows'\n", stderr);
        return 2;
    }
#endif

    if (argc > 1 && !strcmp(argv[1], "check"))
        return run_check(argc, argv);

    const char *dir  = NULL;
    const char *profile = NULL;
    const char *form = NULL;
    bool        testing = false;
    bool        json = false;
    bool        privileged = false;
    const char *privileged_out = NULL;
    const char *theme = NULL;
    double      text_scale = 0;
    bool        rtl = false;
    GPtrArray  *rest = g_ptr_array_new();

    for (int i = 1; i < argc; i++) {
        if (!dir && !strcmp(argv[i], "run"))
            continue;
        /* `bintana test <project> [filter]`: the project's tests instead of
         * the project. A word and not an option, like `run`, because it says
         * what to do rather than how. */
        if (!dir && !testing && !strcmp(argv[i], "test")) {
            testing = true;
            continue;
        }
        if (!dir && !strcmp(argv[i], "--json")) {
            json = true;
            continue;
        }
        if (!dir && (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help"))) {
            usage(false);
            g_ptr_array_unref(rest);
            return 0;
        }
        /*
         * The runtime's version, which had no way out of the binary: it was a
         * JS global and a line in bintana.pc, so a script, a packager or a
         * plugin's configure had to start a project to ask. See BTA_VERSION_STRING.
         */
        if (!dir && !strcmp(argv[i], "--version")) {
            char *text = g_strdup_printf("bintana %s\n", BTA_VERSION_STRING);

            say_text(text, false);
            g_free(text);
            g_ptr_array_unref(rest);
            return 0;
        }
        /* Which of the runtime's parts this host has, where, or why not --
         * the question a packaged application that plays nothing raises. */
        if (!dir && !strcmp(argv[i], "--parts")) {
            char *text = bta_parts_text();

            say_text(text, false);
            g_free(text);
            g_ptr_array_unref(rest);
            return 0;
        }
        /* Debugging is asked for before the project, like every other option,
         * and what it does is in runtime/src/bta_debug.c. */
        if (!dir && !strcmp(argv[i], "--debug")) {
            bta_debug_want();
            continue;
        }
        /*
         * A property of the **run** and not of the project, which is why it is
         * here and not in project.btp: the same project is run under it and
         * not under it, and what decides is whoever pressed the button.
         */
        if (!dir && !strcmp(argv[i], "--strict")) {
            bta_strict_want();
            continue;
        }
        /*
         * The helper side of `Privilege.Run`: the launcher starts this same
         * runtime with `--privileged` and, on Windows, `--out <file>` so the
         * console-less helper has somewhere to print.  Both are internal and
         * are not in the usage text.
         */
        if (!dir && !strcmp(argv[i], "--privileged")) {
            privileged = true;
            continue;
        }
        if (!dir && privileged && !strcmp(argv[i], "--out")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "bintana: --out needs a file\n");
                g_ptr_array_unref(rest);
                return 2;
            }
            privileged_out = argv[++i];
            continue;
        }
        /*
         * `--profile <file>` takes its argument, so the option and the path
         * must sit together before the project (the first bare word is the
         * project; anything after it belongs to the project).
         */
        if (!dir && !strcmp(argv[i], "--profile")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "bintana: --profile needs a file\n");
                usage(true);
                g_ptr_array_unref(rest);
                return 2;
            }
            profile = argv[++i];
            continue;
        }
        /*
         * How the run is to look, and where it starts: each a property of the
         * run and not of the project, for `--strict`'s reason. The IDE's
         * preview is these four; see `apply_look` in bta_runtime.c.
         */
        if (!dir && (!strcmp(argv[i], "--form") || !strcmp(argv[i], "--text-scale") ||
                     !strcmp(argv[i], "--theme"))) {
            if (i + 1 >= argc) {
                fprintf(stderr, "bintana: %s needs a value\n", argv[i]);
                g_ptr_array_unref(rest);
                return 2;
            }
            const char *opt = argv[i], *val = argv[++i];
            if (!strcmp(opt, "--form")) {
                form = val;
            } else if (!strcmp(opt, "--theme")) {
                if (strcmp(val, "dark") && strcmp(val, "light")) {
                    fprintf(stderr, "bintana: --theme is dark or light, not '%s'\n", val);
                    g_ptr_array_unref(rest);
                    return 2;
                }
                theme = val;
            } else {
                char *end = NULL;
                text_scale = g_ascii_strtod(val, &end);
                if (!end || *end || !(text_scale >= 0.5 && text_scale <= 4)) {
                    fprintf(stderr, "bintana: --text-scale is a number between 0.5 "
                                    "and 4, not '%s'\n", val);
                    g_ptr_array_unref(rest);
                    return 2;
                }
            }
            continue;
        }
        if (!dir && !strcmp(argv[i], "--rtl")) {
            rtl = true;
            continue;
        }
        if (!dir && argv[i][0] == '-') {
            fprintf(stderr, "bintana: unknown option '%s'\n", argv[i]);
            g_ptr_array_unref(rest);
            return 2;
        }
        /* First bare word is the project; the rest belongs to the project. */
        if (!dir)
            dir = argv[i];
        else
            g_ptr_array_add(rest, argv[i]);
    }
    g_ptr_array_add(rest, NULL);

    if (!dir) {
        usage(true);
        g_ptr_array_unref(rest);
        return 2;
    }
    /*
     * A project is a directory, and `project.btp` is a project written down as
     * one file: the desktop hands the file over, and the runtime resolves its
     * directory the same way the IDE does. Anything else is still refused --
     * a `.bta` bundle will be a file of its own, not a directory of sources.
     */
    if (g_file_test(dir, G_FILE_TEST_IS_REGULAR) &&
        !g_str_has_suffix(dir, ".btp") && !g_str_has_suffix(dir, ".json")) {
        fprintf(stderr, "bintana: '%s' is not a project directory or a .btp file\n", dir);
        g_ptr_array_unref(rest);
        return 2;
    }
    if (!g_file_test(dir, G_FILE_TEST_IS_DIR) &&
        !g_file_test(dir, G_FILE_TEST_IS_REGULAR)) {
        fprintf(stderr, "bintana: '%s' does not exist\n", dir);
        g_ptr_array_unref(rest);
        return 2;
    }

    if (privileged) {
        if (!bta_privilege_elevated()) {
            fputs("bintana: --privileged must be run elevated\n", stderr);
            g_ptr_array_unref(rest);
            return 2;
        }
        if (privileged_out && !privileged_redirect(privileged_out)) {
            fprintf(stderr, "bintana: cannot write the helper's output to "
                            "'%s'\n", privileged_out);
            g_ptr_array_unref(rest);
            return 1;
        }
    }

    if (!bta_profile_start(profile)) {
        g_ptr_array_unref(rest);
        return 2;
    }

    BtaApp *app = bta_app_new(dir, testing);
    if (!app) {
        bta_profile_finish();
        g_ptr_array_unref(rest);
        return 2;
    }
    app->args = (char **)rest->pdata;

    if (privileged && !app->entry) {
        fputs("bintana: a privileged helper must declare \"main\": a startup "
              "form would open a window as root\n", stderr);
        bta_app_free(app);
        bta_profile_finish();
        g_ptr_array_unref(rest);
        return 2;
    }

    if (form) {
        if (app->entry) {
            fprintf(stderr, "bintana: --form opens a form, and this project "
                            "declares \"main\": it has none to open\n");
            bta_app_free(app);
            bta_profile_finish();
            g_ptr_array_unref(rest);
            return 2;
        }
        /* A form looked at on its own is not *the* program started again: a
         * single-instance project would hand it to the running one, which
         * would raise its own window and open nothing. */
        g_free(app->startup);
        app->startup = g_strdup(form);
        app->single  = false;
    }
    if (json && !testing) {
        fprintf(stderr, "bintana: --json is for `bintana test`\n");
        bta_app_free(app);
        bta_profile_finish();
        g_ptr_array_unref(rest);
        return 2;
    }
    if (testing) {
        app->testing     = true;
        app->test_json   = json;
        app->test_filter = rest->len > 1 ? g_strdup(rest->pdata[0]) : NULL;
        app->single      = false;
    }
    app->text_scale = text_scale;
    app->theme      = g_strdup(theme);
    app->rtl        = rtl;

    /* GApplication would try to parse our arguments as its own. */
    char *fake_argv[] = { argv[0], NULL };
    int   rc = bta_app_run(app, 1, fake_argv);

    bta_app_free(app);
    bta_profile_finish();
    g_ptr_array_unref(rest);   /* holds argv pointers, not copies */
    return rc;
}
