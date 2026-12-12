/*
 * The globals a console program is written with, in one list.
 *
 * Three hosts install them: `bintana-gui` (`install_globals`), the console
 * core (`install_core`) and a `Task` worker (`task_build_worker`). They were
 * three copies of one list, and they drifted -- a worker had no `Key`, and a
 * `Desktop.Entries.Write` there was a `ReferenceError`. What is the same in
 * every host is here; what differs by mode is chosen here too. Each host adds
 * its own above this: widgets and the drawing half in the graphical host,
 * `Text.LineOf` and the metadata stubs in the core, the `Task` shape and the
 * parts a worker may reach in the worker.
 *
 * **The order is the graphical host's**, kept so the same program sees the
 * same names installed in the same order. `bta_task_init` is safe in a worker
 * now: it records the main thread only when called there, and registers the
 * worker's own class on the worker.
 */
#include "bta.h"

void bta_console_install(JSContext *ctx, JSValueConst global,
                         BtaConsoleMode mode, const char *project,
                         GPtrArray *libs, const char *language)
{
    bool worker = mode == BTA_CONSOLE_WORKER;

    bta_profile_init(ctx, global);
    if (worker) {
        bta_console_init_worker(ctx, global);
    } else {
        bta_logger_init(ctx, global);
        bta_console_init(ctx, global);
        bta_message_init(ctx, global);
    }

    bta_sys_init(ctx, global);
    bta_privilege_init(ctx, global, worker);

    bta_bytes_init(ctx, global);
    bta_decimal_init(ctx, global);
    bta_bigfloat_init(ctx, global);
    bta_day_init(ctx, global);

    bta_database_init(ctx, global);
    bta_sqlite_init(ctx, global);
    bta_odbc_init(ctx, global);

    if (worker) {
        bta_http_init_worker(ctx, global);
        bta_socket_init_worker(ctx, global);
        bta_serial_init_worker(ctx, global);
    } else {
        bta_http_init(ctx, global);
        bta_socket_init(ctx, global);
        bta_serial_init(ctx, global);
    }

    bta_cancellable_init(ctx, global);
    bta_task_init(ctx, global);
    bta_lock_init(ctx, global);
    bta_random_init(ctx, global);
    /* The checker is optional and lazy; in the graphical host it is
     * libspelling, in the console and a task the same names with
     * `Available: false`. See bta_spell.c. */
    bta_spell_init(ctx, global);
    bta_gzip_init(ctx, global);
    bta_zlib_init(ctx, global);
    bta_cipher_init(ctx, global);
    bta_zip_init(ctx, global);
    bta_key_init(ctx, global);
    bta_xml_init(ctx, global);

    if (!worker) {
        /* A worker has no loop for their callbacks and must not share the
         * main thread's vault or monitor; it gets the refusing names below. */
        bta_keyring_init(ctx, global);
        bta_desktop_init(ctx, global);
        bta_network_init(ctx, global);
    }

    if (worker)
        bta_locale_init_for(ctx, global, project, libs, language);
    else
        bta_locale_init(ctx, global, project, libs);

    bta_record_init(ctx, global, project, libs);
    bta_class_of_name_init(ctx, global);
    bta_strict_init(ctx, global);

    if (worker) {
        static const struct {
            const char *name;
            const char *why;
        } refused[] = {
            { "Message",  "a task cannot show a message -- report it and let "
                          "the main thread show it" },
            { "Dialog",   "a task cannot open a dialog -- report it and let "
                          "the main thread ask" },
            { "Screen",   "a task cannot ask the screen -- report the size it "
                          "needs and let the main thread ask" },
            { "Clipboard", "a task cannot use the clipboard -- report it and "
                           "let the main thread copy it" },
            { "Keyring",  "a task cannot use the desktop vault -- report the "
                          "secret and let the main thread store it" },
            { "Desktop",  "a task cannot use the desktop -- report the path "
                          "and let the main thread open it" },
            { "Network",  "a task cannot watch the network -- report it and "
                          "let the main thread ask" },
        };

        for (size_t i = 0; i < G_N_ELEMENTS(refused); i++)
            bta_stub_global(ctx, global, refused[i].name, refused[i].why);
    }
}
