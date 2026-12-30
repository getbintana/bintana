/*
 * File, Dir and Exec.
 *
 * The IDE needs to list a project, read and write its files, and run it while
 * showing the output -- so these are runtime features, not IDE plumbing.
 *
 * Exec takes an argv array and never a shell string: there is no shell to
 * quote for, so a filename with a space or a quote cannot turn into a command.
 */
#include "bta.h"

#include <glib/gstdio.h>

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/*
 * The one genuinely Unix shape here is `Exec`'s third stream: on Unix it is a
 * pipe whose writing end becomes descriptor 3 in the child and
 * `GUnixInputStream` reads the other end.  Windows has neither, so that half
 * is a named pipe named in `BINTANA_CONTROL_PIPE` and read on a thread; the
 * `bintana --debug` child opens it, and any other child can too.  The rest is
 * GLib, with `uname` asked through `g_get_os_info`.
 */
#ifndef G_OS_WIN32
#include <fcntl.h>
#include <gio/gunixinputstream.h>
#include <sys/utsname.h>
#endif

#ifdef G_OS_WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

/*
 * Where this binary is, which every platform answers its own way: `/proc` on
 * Linux, `GetModuleFileName` on Windows.
 *
 * One helper because two callers ask it and neither may drift from the other:
 * the runtime re-invokes itself (`Application.Executable`, which the IDE
 * spawns a project with) and finds its libraries one hop from the binary
 * (`lib_candidates`).  A path that resolves in one of those and not the other
 * is a program that runs but cannot `uses` anything.
 *
 * NULL when it cannot be known, which is a state both callers handle: the
 * library search falls back to its other five places, and `Executable` answers
 * the bare word `bintana`.
 */
char *bta_exe_path(void)
{
#ifdef G_OS_WIN32
    wchar_t wide[32768];
    DWORD   n = GetModuleFileNameW(NULL, wide, G_N_ELEMENTS(wide));

    if (n == 0 || n >= G_N_ELEMENTS(wide))
        return NULL;
    return g_utf16_to_utf8((const gunichar2 *)wide, (glong)n, NULL, NULL, NULL);
#elif defined(__APPLE__)
    /* Darwin has no `/proc`: `_NSGetExecutablePath` answers the path, which may
     * still contain `..` or a symlink, so `realpath` settles it the way the
     * Linux readlink does. */
    uint32_t size = 0;

    _NSGetExecutablePath(NULL, &size);
    if (size == 0)
        return NULL;

    char *buf = g_malloc(size);
    if (_NSGetExecutablePath(buf, &size) != 0) {
        g_free(buf);
        return NULL;
    }
    char *real = realpath(buf, NULL);
    if (real) {
        g_free(buf);
        return real;
    }
    return buf;
#else
    return g_file_read_link("/proc/self/exe", NULL);
#endif
}

/* ------------------------------------------------------------------ File */

/*
 * A path has to be a path, and `JS_ToCString` is the wrong road for one.
 *
 * It converts anything: `File.Save(undefined, t)` wrote a file called
 * `./undefined`, `File.Delete(undefined)` deleted it, and `File.Save(p, rec)`
 * without the `Serialize()` replaced the file with `[object Object]` -- all
 * atomically, and all silent. A number or an object in a position whose value
 * is a file name is a mistake being made, so it is named here instead.
 */
const char *bta_file_path(JSContext *ctx, JSValueConst v, const char *who)
{
    if (!JS_IsString(v)) {
        JS_ThrowTypeError(ctx, "%s expects a path, as a string", who);
        return NULL;
    }
    return JS_ToCString(ctx, v);
}

static JSValue sys_file_load_in(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, GCancellable *cancel)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "File.Load(path) needs a path");

    const char *path = bta_file_path(ctx, argv[0], "File.Load");
    if (!path)
        return JS_EXCEPTION;

    char   *data = NULL;
    gsize   len  = 0;
    GError *err  = NULL;
    GFile  *file = g_file_new_for_path(path);

    if (!g_file_load_contents(file, cancel,
                              &data, &len, NULL, &err)) {
        JSValue e = bta_throw_text(ctx, "cannot read %s: %s", path,
                                   bta_gerror_text(err));
        g_clear_error(&err);
        g_object_unref(file);
        JS_FreeCString(ctx, path);
        return e;
    }
    g_object_unref(file);

    /* The same promise `bta_read_file` makes: a BOM is a text marker, not
     * content.  Bytes with none are copied unchanged, which is what keeps a
     * Latin-1 source file's bytes and `LoadBytes`'s byte-for-byte road. */
    gsize   text_len = 0;
    char   *text     = bta_text_from_bytes(data, len, &text_len);

    g_free(data);
    if (!text) {
        JSValue e = bta_throw_text(ctx, "cannot read %s: out of memory", path);

        JS_FreeCString(ctx, path);
        return e;
    }
    JS_FreeCString(ctx, path);

    JSValue v = JS_NewStringLen(ctx, text, text_len);
    g_free(text);
    return v;
}
BTA_CANCEL_SCOPED(sys_file_load, "File.Load")

/*
 * What `Save` and `SaveBytes` write with: **through a link, not over it**.
 *
 * The write is a temporary renamed over the target, and over a symbolic link
 * that replaces the link: the file it pointed at kept the old text, and a
 * linked configuration came apart without a word. So the name is followed
 * first, as every program that opens a file to write it follows it; one that
 * points at nothing yet creates what it points at. Here and not in
 * `bta_graceful_fs_write`, which the zip reader also writes with: an archive
 * must not write through a link it finds.
 */
static bool file_write(const char *path, const char *data, size_t len, GError **err)
{
    char *at = g_strdup(path);

#ifdef G_OS_UNIX
    for (int hops = 0; hops < 40 && g_file_test(at, G_FILE_TEST_IS_SYMLINK); hops++) {
        char *to = g_file_read_link(at, NULL);

        if (!to)
            break;
        if (!g_path_is_absolute(to)) {
            char *dir  = g_path_get_dirname(at);
            char *full = g_build_filename(dir, to, NULL);

            g_free(dir);
            g_free(to);
            to = full;
        }
        g_free(at);
        at = to;
    }
#endif
    bool ok = bta_graceful_fs_write(at, data, (gssize)len, err);

    g_free(at);
    return ok;
}

static JSValue sys_file_save(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "File.Save(path, text) needs a path");

    const char *path = bta_file_path(ctx, argv[0], "File.Save");
    if (!path)
        return JS_EXCEPTION;

    /* And the text is text: a record without its `Serialize()` used to be
     * written as `[object Object]`. */
    if (argc < 2 || !JS_IsString(argv[1])) {
        JS_FreeCString(ctx, path);
        return JS_ThrowTypeError(ctx, "File.Save(path, text) needs the text, "
                                      "as a string -- `Serialize()` is what turns "
                                      "a record into one");
    }

    size_t      len  = 0;
    const char *text = JS_ToCStringLen(ctx, &len, argv[1]);
    if (!text) {
        JS_FreeCString(ctx, path);
        return JS_EXCEPTION;
    }

    GError *err = NULL;
    /* A JS string lives in memory, so it cannot outgrow G_MAXSSIZE; the cast
     * is for the signedness of the length the write takes. */
    bool ok = file_write(path, text, len, &err);

    JS_FreeCString(ctx, text);
    if (!ok) {
        JSValue e = bta_throw_text(ctx, "cannot write %s: %s", path,
                                   bta_gerror_text(err));
        g_clear_error(&err);
        JS_FreeCString(ctx, path);
        return e;
    }
    JS_FreeCString(ctx, path);
    return JS_UNDEFINED;
}

/*
 * `File.Append(path, text)` -- a line onto the end of a file, without reading
 * it.
 *
 * Writing a log or a CSV line by line used to be `Load` + `Save`: the whole
 * file through memory and back for every line, which is O(n²) for n lines, and
 * a window in which a line another writer put there is overwritten. The
 * operation that was missing is `g_file_append_to`, and the file is created
 * when it is not there.
 */
static JSValue sys_file_append(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    if (argc < 2)
        return JS_ThrowTypeError(ctx,
            "File.Append(path, text) needs a path and the text");

    const char *path = bta_file_path(ctx, argv[0], "File.Append");
    if (!path)
        return JS_EXCEPTION;

    if (!JS_IsString(argv[1])) {
        JS_FreeCString(ctx, path);
        return JS_ThrowTypeError(ctx, "File.Append(path, text) needs the text, "
                                      "as a string");
    }

    size_t      len  = 0;
    const char *text = JS_ToCStringLen(ctx, &len, argv[1]);
    if (!text) {
        JS_FreeCString(ctx, path);
        return JS_EXCEPTION;
    }

    GFile            *file  = g_file_new_for_path(path);
    GError           *error = NULL;
    GFileOutputStream *out  = g_file_append_to(file, G_FILE_CREATE_NONE, NULL,
                                               &error);
    JSValue           e     = JS_UNDEFINED;

    if (!out) {
        e = bta_throw_text(ctx, "cannot append to %s: %s", path,
                           bta_gerror_text(error));
    } else {
        gsize written = 0;

        if (!g_output_stream_write_all(G_OUTPUT_STREAM(out), text, len,
                                       &written, NULL, &error))
            e = bta_throw_text(ctx, "cannot write %s: %s", path,
                               bta_gerror_text(error));
        else if (!g_output_stream_close(G_OUTPUT_STREAM(out), NULL, &error))
            e = bta_throw_text(ctx, "cannot close %s: %s", path,
                               bta_gerror_text(error));
        g_object_unref(out);
    }

    g_clear_error(&error);
    g_object_unref(file);
    JS_FreeCString(ctx, text);
    JS_FreeCString(ctx, path);
    return e;
}

enum { FT_EXISTS, FT_ISDIR };

static JSValue sys_file_test(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, int magic)
{
    /* Only a string can name a file: `File.Exists(undefined)` asked about a
     * file called `./undefined`. Anything else exists nowhere, which is the
     * answer this question has always given a missing path. */
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_NewBool(ctx, false);
    const char *path = JS_ToCString(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;

    bool r = g_file_test(path, magic == FT_ISDIR ? G_FILE_TEST_IS_DIR
                                                 : G_FILE_TEST_EXISTS);
    JS_FreeCString(ctx, path);
    return JS_NewBool(ctx, r);
}

/* Purely lexical, so it also works for a path that does not exist yet. */
static JSValue sys_file_absolute(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    const char *path = argc > 0 ? bta_file_path(ctx, argv[0], "Path.Absolute") : NULL;
    if (!path)
        return JS_ThrowTypeError(ctx, "Path.Absolute(path) needs a path");

    char   *abs = g_canonicalize_filename(path, NULL);
    JSValue v   = JS_NewString(ctx, abs);
    g_free(abs);
    JS_FreeCString(ctx, path);
    return v;
}

/*
 * Whether a path stands on its own, which is a question the **platform**
 * answers and a leading slash does not: `/x` is absolute on POSIX and so is
 * `\x` on Windows, but `C:\x` is absolute there and starts with a letter.  The
 * answer is `g_path_is_absolute`'s -- `C:\x`, `C:/x` and a UNC share are
 * absolute on Windows; `C:` and `C:x` are drive-relative, and `/x` is rooted
 * on the current drive but still absolute by this rule.
 *
 * Purely lexical, like `Absolute`: nothing is asked of the disk, so a path that
 * does not exist yet answers like any other.
 */
static JSValue sys_file_is_absolute(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    const char *path = argc > 0 ? bta_file_path(ctx, argv[0], "Path.IsAbsolute") : NULL;
    if (!path)
        return JS_ThrowTypeError(ctx, "Path.IsAbsolute(path) needs a path");

    bool abs = g_path_is_absolute(path);
    JS_FreeCString(ctx, path);
    return JS_NewBool(ctx, abs);
}

/*
 * Path parts, and the names are prefixed for a reason worth keeping: this file
 * includes `windows.h` on Windows, which is a macro minefield -- `PP_NAME` is
 * `4` there (`wincrypt.h`), so a plain `enum { PP_NAME, PP_DIR, ... }` is
 * `expected identifier before numeric constant` and every constant after it is
 * never declared.  Ours are ours.
 */
enum { BTA_PATH_NAME, BTA_PATH_DIR, BTA_PATH_EXT, BTA_PATH_STEM };

/*
 * What follows the last dot of the *name* and not of a directory: `/x.y/z` has
 * no extension, and `/x/y.js` has `js` -- without the dot, which is the one
 * spelling this runtime has for it.  Answers a pointer into `path`, or "".
 *
 * Split out because `Path.IsExtension` is the same question with a comparison
 * on the end, and two implementations of "where does the extension start" is
 * how a `Path.Extension` and a `Path.IsExtension` come to disagree.
 */
static const char *path_extension(const char *path)
{
    const char *dot = strrchr(path, '.');
    const char *sep = NULL;

    /* Both separators are separators on Windows, and a name is data: a `.` in
     * a directory called `x.y` is not an extension just because the path was
     * spelled with forward slashes. */
    for (const char *p = path; *p; p++)
        if (G_IS_DIR_SEPARATOR(*p))
            sep = p;

    return (dot && (!sep || dot > sep)) ? dot + 1 : "";
}

static JSValue sys_path_part(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, int magic)
{
    const char *path = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!path)
        return JS_ThrowTypeError(ctx, "a path is required");

    char   *out = NULL;
    JSValue v;

    switch (magic) {
    case BTA_PATH_NAME:
        out = g_path_get_basename(path);
        break;
    case BTA_PATH_DIR:
        out = g_path_get_dirname(path);
        break;
    case BTA_PATH_EXT:
        out = g_strdup(path_extension(path));
        break;
    default: {
        char       *base = g_path_get_basename(path);
        const char *dot  = strrchr(base, '.');
        out = dot && dot != base ? g_strndup(base, dot - base) : g_strdup(base);
        g_free(base);
        break;
    }
    }
    JS_FreeCString(ctx, path);

    v = JS_NewString(ctx, out);
    g_free(out);
    return v;
}

/*
 * `Path.Within(path, root)` and `Path.Relative(path, root)` -- the question and
 * the spelling, the pair `HasCommand` and `Exec` already are.
 *
 * Both are **lexical**: a `GFile` is a path and not a handle, and
 * `g_file_get_relative_path` compares one against the other without asking the
 * disk, so a path that does not exist yet is answered like any other.  What
 * `GFile` does bring is the part a hand-written prefix test gets wrong: the
 * separators are components, so `/home/u/proj2` is not inside `/home/u/proj`,
 * and `.`, `..`, `//` and a trailing slash are settled on the way in.
 *
 * `Relative` answers the path unchanged when there is no relative spelling --
 * that is what a tree showing files from inside and outside the project wants
 * -- and `""` for the root itself, the same empty folder `Ide.Classes` uses.
 * `Within` is for a caller that has to tell the two apart, and counts the root
 * as inside itself.
 */
static JSValue sys_file_within(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    const char *path = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    const char *root = argc > 1 ? JS_ToCString(ctx, argv[1]) : NULL;

    if (!path || !root) {
        if (path) JS_FreeCString(ctx, path);
        if (root) JS_FreeCString(ctx, root);
        return JS_ThrowTypeError(ctx, "Path.Within(path, root) needs two paths");
    }

    GFile *r   = g_file_new_for_path(root);
    GFile *p   = g_file_new_for_path(path);
    char  *rel = g_file_get_relative_path(r, p);

    bool within = rel != NULL || g_file_equal(r, p);

    g_free(rel);
    g_object_unref(p);
    g_object_unref(r);
    JS_FreeCString(ctx, path);
    JS_FreeCString(ctx, root);
    return JS_NewBool(ctx, within);
}

static JSValue sys_file_relative(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    const char *path = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    const char *root = argc > 1 ? JS_ToCString(ctx, argv[1]) : NULL;

    if (!path || !root) {
        if (path) JS_FreeCString(ctx, path);
        if (root) JS_FreeCString(ctx, root);
        return JS_ThrowTypeError(ctx, "Path.Relative(path, root) needs two paths");
    }

    GFile *r   = g_file_new_for_path(root);
    GFile *p   = g_file_new_for_path(path);
    char  *rel = g_file_get_relative_path(r, p);

#ifdef G_OS_WIN32
    /* **A relative spelling is a name inside a tree, and it uses `/` on every
     * platform**: it is what a project writes in `sources`, what a tree keys
     * its rows by and what a message names, and Windows takes `/` in any path.
     * The native `\` made the IDE ask its tree for `tests\InvoiceTest.js`, a
     * row keyed `tests/InvoiceTest.js`, and throw (2026-11-12). */
    if (rel)
        g_strdelimit(rel, "\\", '/');
#endif

    /* No relative spelling, and not the root itself: the path it was given. */
    const char *out = rel ? rel : (g_file_equal(r, p) ? "" : path);

    JSValue v = JS_NewString(ctx, out);

    g_free(rel);
    g_object_unref(p);
    g_object_unref(r);
    JS_FreeCString(ctx, path);
    JS_FreeCString(ctx, root);
    return v;
}

/*
 * `Path.IsExtension(path, extension)`: the case-insensitive question, which is
 * the one almost every caller has -- `Path.Extension` answers the case that was
 * on disk, which is right, and the fold was then written by hand 43 times.
 *
 * The dot is optional on the argument because both spellings are in the world
 * (our `Extension` has none, .NET's has one), and a *suffix* is refused rather
 * than silently never matching: `"tar.gz"` is not an extension this runtime can
 * answer for, since `Extension` stops at the last dot.
 */
static JSValue sys_file_is_extension(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv)
{
    const char *path = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    const char *want = argc > 1 ? JS_ToCString(ctx, argv[1]) : NULL;

    if (!path || !want) {
        if (path) JS_FreeCString(ctx, path);
        if (want) JS_FreeCString(ctx, want);
        return JS_ThrowTypeError(ctx,
            "Path.IsExtension(path, extension) needs a path and an extension");
    }

    const char *ext = *want == '.' ? want + 1 : want;

    if (*ext == '\0' || strchr(ext, '.')) {
        JSValue e = JS_ThrowTypeError(ctx,
            "Path.IsExtension takes one extension and not a suffix: '%s'", want);
        JS_FreeCString(ctx, path);
        JS_FreeCString(ctx, want);
        return e;
    }

    bool same = g_ascii_strcasecmp(path_extension(path), ext) == 0;

    JS_FreeCString(ctx, path);
    JS_FreeCString(ctx, want);
    return JS_NewBool(ctx, same);
}

/*
 * A path with its `.` and `..` worked out **by the letters**, the way Node's
 * `path.join` and Go's `filepath.Clean` do it: `a/./b` is `a/b`, `a/x/../b` is
 * `a/b`, a doubled separator is one, and `..` at the root of an absolute path
 * stays at the root. A relative path keeps the `..` it cannot climb out of
 * (`../x` is still `../x`). Nothing is asked of the disk, so a `..` after a
 * symbolic link goes back up the name and not the link's target -- which is
 * the trade every one of those makes, and the reason this is `Join` and not
 * `Absolute`.
 */
static char *path_clean(const char *path)
{
    const char *rest = g_path_skip_root(path);
    GString    *out  = g_string_new(NULL);
    GPtrArray  *keep = g_ptr_array_new();
    char      **parts;

    if (rest)                               /* "/" here, "C:\" on Windows */
        g_string_append_len(out, path, rest - path);
    else
        rest = path;

    parts = g_strsplit_set(rest, G_IS_DIR_SEPARATOR('\\') ? "/\\" : "/", -1);
    for (char **p = parts; *p; p++) {
        if (!**p || !strcmp(*p, "."))
            continue;
        if (!strcmp(*p, "..")) {
            if (keep->len && strcmp(g_ptr_array_index(keep, keep->len - 1), ".."))
                g_ptr_array_remove_index(keep, keep->len - 1);
            else if (!out->len)             /* relative: nothing left to climb */
                g_ptr_array_add(keep, *p);
            continue;                       /* absolute: the root has no parent */
        }
        g_ptr_array_add(keep, *p);
    }

    for (guint i = 0; i < keep->len; i++) {
        if (i)
            g_string_append_c(out, G_DIR_SEPARATOR);
        g_string_append(out, g_ptr_array_index(keep, i));
    }
    if (!out->len)
        g_string_append_c(out, '.');

    g_ptr_array_unref(keep);
    g_strfreev(parts);
    return g_string_free(out, FALSE);
}

static JSValue sys_file_join(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    GPtrArray *parts = g_ptr_array_new_with_free_func(g_free);

    for (int i = 0; i < argc; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);
        if (!s) {
            g_ptr_array_unref(parts);
            return JS_EXCEPTION;
        }
        g_ptr_array_add(parts, g_strdup(s));
        JS_FreeCString(ctx, s);
    }
    g_ptr_array_add(parts, NULL);

    char   *built  = g_build_filenamev((char **)parts->pdata);
    char   *joined = *built ? path_clean(built) : g_strdup("");
    JSValue v      = JS_NewString(ctx, joined);
    g_free(joined);
    g_free(built);
    g_ptr_array_unref(parts);
    return v;
}

static JSValue sys_file_rename(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "File.Rename(from, to) needs both paths");

    const char *from = bta_file_path(ctx, argv[0], "File.Rename");
    if (!from)
        return JS_EXCEPTION;
    const char *to = bta_file_path(ctx, argv[1], "File.Rename");
    if (!to) {
        JS_FreeCString(ctx, from);
        return JS_EXCEPTION;      /* it threw on the way; that stands */
    }

    /* Refuse to clobber: renaming over an existing file loses it silently. */
    JSValue e = JS_UNDEFINED;
    if (g_file_test(to, G_FILE_TEST_EXISTS))
        e = bta_throw_text(ctx, "%s already exists", to);
    else if (bta_graceful_fs_rename(from, to) != 0)
        e = JS_ThrowPlainError(ctx, "cannot rename %s to %s", from, to);

    JS_FreeCString(ctx, from);
    JS_FreeCString(ctx, to);
    return e;
}

/*
 * File.Copy(from, to)
 *
 * **The only way to copy a file that is not text.** `Load` hands back a JS
 * string and `Save` writes one, which is exactly right for source and exactly
 * wrong for a PNG: the bytes go through a text decoding that does not survive
 * them. There was no other road -- a project could read its own image and had no
 * way to put one anywhere.
 *
 * Refuses to clobber, like `Rename` and for the same reason: overwriting is a
 * thing one means to do, and doing it by accident is silent.
 */
static JSValue sys_file_copy_in(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, GCancellable *cancel)
{
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "File.Copy(from, to) needs both paths");

    const char *from = bta_file_path(ctx, argv[0], "File.Copy");
    if (!from)
        return JS_EXCEPTION;
    const char *to = bta_file_path(ctx, argv[1], "File.Copy");
    if (!to) {
        JS_FreeCString(ctx, from);
        return JS_EXCEPTION;      /* it threw on the way; that stands */
    }

    JSValue e = JS_UNDEFINED;
    if (g_file_test(to, G_FILE_TEST_EXISTS)) {
        e = bta_throw_text(ctx, "%s already exists", to);
    } else {
        GFile  *src = g_file_new_for_path(from);
        GFile  *dst = g_file_new_for_path(to);
        GError *error = NULL;

        if (!g_file_copy(src, dst, G_FILE_COPY_NONE,
                         cancel, NULL, NULL, &error))
            e = bta_throw_text(ctx, "cannot copy %s to %s: %s", from, to,
                               bta_gerror_text(error));
        g_clear_error(&error);
        g_object_unref(src);
        g_object_unref(dst);
    }

    JS_FreeCString(ctx, from);
    JS_FreeCString(ctx, to);
    return e;
}
BTA_CANCEL_SCOPED(sys_file_copy, "File.Copy")

/*
 * File.Info(path) -- what the desktop knows about a file, in one call.
 *
 * `{ Size, Modified, Type, Icon, IsDir }`, or `null` when there is no such file.
 *
 * All five come from one `g_file_query_info`, which is the point: asking the
 * size, the time and the type separately is three trips through the filesystem
 * for one answer, and the two that are *not* obvious are the ones worth having.
 *
 *   Type   the content type -- "image/png", "text/x-javascript". A *value*, not
 *          a description: GIO's human-readable one is translated by GIO into
 *          the desktop's language, which is prose no catalogue of ours could
 *          reach and nothing could test against.
 *
 *   Icon   the name the desktop draws for that kind of file. Which is what a
 *          file tree wants and what one otherwise writes a table for -- the
 *          IDE's own has a row per category, and every row is a guess at what
 *          the theme calls things.
 *
 * `Modified` is a real `Date` rather than a number: it is a moment, and every
 * question one asks of it (is this newer than what I read?) is a comparison
 * `Date` already does.
 */
static const char *mime_for_extension(const char *path)
{
    static const struct { const char *ext, *type; } types[] = {
        { "pdf",  "application/pdf" },
        { "png",  "image/png" },
        { "jpg",  "image/jpeg" },
        { "jpeg", "image/jpeg" },
        { "gif",  "image/gif" },
        { "svg",  "image/svg+xml" },
        { "webp", "image/webp" },
        { "js",   "text/javascript" },
        { "mjs",  "text/javascript" },
        { "json", "application/json" },
        { "txt",  "text/plain" },
        { "css",  "text/css" },
        { "html", "text/html" },
        { "htm",  "text/html" },
        { "xml",  "application/xml" },
        { "md",   "text/markdown" },
        { "csv",  "text/csv" },
        { NULL, NULL },
    };
    const char *ext = path_extension(path);

    if (!*ext)
        return NULL;
    for (int i = 0; types[i].ext; i++)
        if (!g_ascii_strcasecmp(ext, types[i].ext))
            return types[i].type;
    return NULL;
}

static JSValue sys_file_info_in(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, GCancellable *cancel)
{
    const char *path = argc > 0 ? bta_file_path(ctx, argv[0], "File.Info") : NULL;
    if (!path)
        return JS_ThrowTypeError(ctx, "File.Info(path) needs a path");

    GFile     *file = g_file_new_for_path(path);
    GError    *err  = NULL;
    GFileInfo *info = g_file_query_info(file,
        G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_STANDARD_TYPE ","
        G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE "," G_FILE_ATTRIBUTE_STANDARD_ICON ","
        G_FILE_ATTRIBUTE_TIME_MODIFIED "," G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
        G_FILE_QUERY_INFO_NONE, cancel, &err);

    g_object_unref(file);

    /* Absent is an ordinary state and not a fault: asking about a file that is
     * not there is how one finds out that it is not there.  A cancelled query
     * is not absent, though, and saying null would turn a stop into a missing
     * file the caller might report as one. */
    if (!info) {
        JS_FreeCString(ctx, path);
        if (err && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            g_clear_error(&err);
            return JS_ThrowPlainError(ctx, "File.Info: cancelled");
        }
        g_clear_error(&err);
        return JS_NULL;
    }

    /*
     * **A platform without a shared MIME database answers the extension.**
     * Windows' `GFileInfo` reports `.pdf` and `.png` when there is no MIME
     * database to consult; a program asking *what is this* deserves the type
     * a PDF has, not a second spelling of its suffix.  The fallback is only
     * for the common media types and only when the platform answered with a
     * dot; a real content type is never overruled.
     */
    const char *type = g_file_info_get_content_type(info);
    const char *fallback = (!type || !*type || type[0] == '.')
                               ? mime_for_extension(path) : NULL;

    JS_FreeCString(ctx, path);

    JSValue out = JS_NewObject(ctx);

    JS_SetPropertyStr(ctx, out, "Size",
                      JS_NewInt64(ctx, g_file_info_get_size(info)));
    JS_SetPropertyStr(ctx, out, "IsDir",
                      JS_NewBool(ctx, g_file_info_get_file_type(info)
                                          == G_FILE_TYPE_DIRECTORY));

    const char *shown = (type && *type && type[0] != '.') ? type
                        : fallback ? fallback
                        : type ? type : "";
    JS_SetPropertyStr(ctx, out, "Type", JS_NewString(ctx, shown));

    /*
     * To the millisecond, which is what a Date is.  Truncating to the second --
     * `g_date_time_to_unix` alone, which is what this did -- makes two saves
     * inside one second the same instant, and anything comparing a file against
     * what it read a moment ago then sees no change.  The microseconds cost one
     * more attribute in the query.
     */
    GDateTime *when = g_file_info_get_modification_date_time(info);
    JS_SetPropertyStr(ctx, out, "Modified",
                      when ? JS_NewDate(ctx, (double)g_date_time_to_unix(when) * 1000.0 +
                                             g_date_time_get_microsecond(when) / 1000.0)
                           : JS_NULL);
    if (when)
        g_date_time_unref(when);

    /*
     * A themed icon is a *list*, best first, and the desktop is expected to try
     * them in order -- so what is handed back is the first name this theme
     * really draws, by the same rule everything else here follows.
     */
    const char *icon_name = NULL;
    char       *derived   = NULL;
#ifndef BTA_HEADLESS
    GIcon      *icon      = g_file_info_get_icon(info);

    if (G_IS_THEMED_ICON(icon)) {
        const char * const *names = g_themed_icon_get_names(G_THEMED_ICON(icon));
        for (int i = 0; names && names[i] && !icon_name; i++)
            if (bta_icon_available(NULL, names[i]))
                icon_name = names[i];
    }

    /*
     * **And a type the platform did not name has the icon its type names.**
     * Windows hands back no themed icon a theme draws for `.png`, so a PNG
     * said `image/png` and had no icon at all (2026-11-12). The freedesktop
     * names are derived from the type -- `image-png`, then `image-x-generic`
     * -- and the first one the theme really draws is the answer, as above.
     */
    if (!icon_name && *shown && strchr(shown, '/')) {
        const char *slash = strchr(shown, '/');
        char *candidates[2] = {
            g_strdelimit(g_strdup(shown), "/", '-'),
            g_strdup_printf("%.*s-x-generic", (int)(slash - shown), shown),
        };
        for (int i = 0; i < 2; i++) {
            if (!derived && bta_icon_available(NULL, candidates[i]))
                derived = candidates[i];
            else
                g_free(candidates[i]);
        }
        icon_name = derived;
    }
#else
    /* No theme to ask, and a console tool reads the type, not the picture. */
    (void)icon_name;
#endif
    JS_SetPropertyStr(ctx, out, "Icon", JS_NewString(ctx, icon_name ? icon_name : ""));
    g_free(derived);

    g_object_unref(info);
    return out;
}
BTA_CANCEL_SCOPED(sys_file_info, "File.Info")

/* ------------------------------------------------------------- File.Watch
 *
 * Being told when a file changes underneath, which nothing here could ask
 * before: an editor open on a file somebody else rewrote had no way to know,
 * and the only cure was remembering to reload by hand.
 *
 * `File.Watch(path, (event, path) => ...)` answers with something that can be
 * stopped -- the same bargain `Timer.After` makes, and for the same reason: a
 * bare id would have to be kept somewhere by every caller.
 *
 * **Only settled events are reported.** A save is a burst -- CHANGED while the
 * bytes go out, then CHANGES_DONE_HINT -- and an editor that reacted to each
 * would put its notice up mid-write, on a file that is briefly half there. And
 * many editors do not write in place at all: they write a temporary file and
 * rename it over the target, which arrives as a rename or a move rather than as
 * a change. Both roads end in one "Changed".
 *
 * **A deletion waits for the replacement that may follow it.** Windows reports
 * an atomic save as DELETED and then CHANGED -- or as a bare CREATED for a path
 * that was already there -- and a caller that acted on the first would close
 * the file it was just told to reload. The deletion is held for
 * `WATCH_SETTLE_MS`; if the path is back by then, the pair is one "Changed".
 * A path that is still gone is "Deleted", `WATCH_SETTLE_MS` later than before
 * -- a delay no caller of this API can observe as wrong, and the one that
 * makes the two platforms agree.
 */
#define WATCH_SETTLE_MS 200

typedef struct {
    JSContext    *ctx;
    JSValue       cb;
    GFileMonitor *monitor;
    int           id;

    /* A "Deleted" waiting to see whether an atomic replace follows it. */
    guint         settle_id;
    char         *pending_path;

    /* Whether the path was there when the watch started, or since.  A
     * "Created" for a path that was already there is an atomic replace, not a
     * new file: Windows reports one that way. */
    bool          existed;

    /*
     * Whether this watch is inside its own callback, and whether it was stopped
     * while it was.
     *
     * **A watch is routinely stopped from within its own callback**, and it is
     * not an exotic thing to do: an editor told that its file changed underneath
     * reloads it, and reloading means watching the new file instead -- so `Stop`
     * runs with `on_file_changed` still on the stack, one frame down.
     * `examples/notes` does exactly that, and doing it used to be a segfault:
     * the job was freed and then read back by the lines after the call.
     *
     * So stopping in here only *marks*, and the freeing is done by the frame
     * that owns the job once it is finished with it.
     */
    bool          calling;
    bool          dead;
} WatchJob;

static GList *watch_jobs;    /* WatchJob*, watches in flight */
static int    watch_next_id = 1;

static void watch_job_free(WatchJob *job)
{
    watch_jobs = g_list_remove(watch_jobs, job);

    if (job->monitor) {
        g_signal_handlers_disconnect_by_data(job->monitor, job);
        g_file_monitor_cancel(job->monitor);
        g_object_unref(job->monitor);
    }
    if (job->settle_id) {
        g_source_remove(job->settle_id);
        job->settle_id = 0;
    }
    g_free(job->pending_path);
    JS_FreeValue(job->ctx, job->cb);
    g_free(job);
}

static const char *watch_event_name(GFileMonitorEvent event)
{
    switch (event) {
    case G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT: return "Changed";
    case G_FILE_MONITOR_EVENT_RENAMED:           return "Changed";
    case G_FILE_MONITOR_EVENT_MOVED_IN:          return "Created";
    case G_FILE_MONITOR_EVENT_CREATED:           return "Created";
    case G_FILE_MONITOR_EVENT_MOVED_OUT:         return "Deleted";
    case G_FILE_MONITOR_EVENT_DELETED:           return "Deleted";
    default:                                     return NULL;
    }
}

/*
 * What the callback is told, and the one place a stopped watch is freed.
 *
 * The context is taken *before* the call and used after it, and the job is not
 * touched again once `dead` has been read: everything below the call has to
 * keep working for a watch that stopped itself half a frame ago.
 */
static void watch_emit(WatchJob *job, const char *name, const char *path)
{
    JSContext *ctx = job->ctx;

    JSValue argv[2] = { JS_NewString(ctx, name),
                        JS_NewString(ctx, path ? path : "") };

    job->calling = true;
    JSValue r = JS_Call(ctx, job->cb, JS_UNDEFINED, 2, argv);

    if (JS_IsException(r))
        bta_dump_error(ctx);

    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, argv[0]);
    JS_FreeValue(ctx, argv[1]);
    bta_drain_jobs(JS_GetRuntime(ctx));   /* which can also stop this watch */

    job->calling = false;
    if (job->dead)
        watch_job_free(job);
}

/*
 * The held "Deleted" has waited long enough.
 *
 * If the path is back, the deletion was the first half of an atomic replace
 * and the second half is the event the caller wants: one "Changed".  If it is
 * still gone, it was a real deletion.  `settle_id` is cleared before the call,
 * so a watch stopped inside its own callback does not remove the source that
 * is already running.
 */
static gboolean watch_settle(gpointer data)
{
    WatchJob *job  = data;
    char     *path;

    job->settle_id = 0;
    path = job->pending_path;
    job->pending_path = NULL;

    if (!job->dead) {
        if (path && g_file_test(path, G_FILE_TEST_EXISTS)) {
            job->existed = true;
            watch_emit(job, "Changed", path);
        } else {
            job->existed = false;
            watch_emit(job, "Deleted", path);
        }
    }

    g_free(path);
    return G_SOURCE_REMOVE;
}

static void on_file_changed(GFileMonitor *monitor, GFile *file, GFile *other,
                            GFileMonitorEvent event, gpointer user_data)
{
    WatchJob   *job  = user_data;
    const char *name = watch_event_name(event);
    if (!name)
        return;

    /* The file it ends up being: a rename reports where it went. */
    char *path = g_file_get_path(other && event == G_FILE_MONITOR_EVENT_RENAMED
                                     ? other : file);

    if (g_str_equal(name, "Deleted")) {
        /* An atomic save is DELETED and then CHANGED.  Hold the deletion for
         * a moment; `watch_settle` decides which of the two it was. */
        if (job->settle_id)
            g_source_remove(job->settle_id);
        g_free(job->pending_path);
        job->pending_path = g_strdup(path ? path : "");
        job->settle_id = g_timeout_add(WATCH_SETTLE_MS, watch_settle, job);
    } else if (job->settle_id) {
        /* The path is back: one replacement, one "Changed". */
        g_source_remove(job->settle_id);
        job->settle_id = 0;
        g_free(job->pending_path);
        job->pending_path = NULL;
        job->existed = true;
        watch_emit(job, "Changed", path);
    } else if (g_str_equal(name, "Created") && job->existed) {
        /* Windows can report an atomic replace as CREATED as well: the path
         * was already there, so this is a change rather than a new file. */
        watch_emit(job, "Changed", path);
    } else if (g_str_equal(name, "Changed") && !job->existed) {
        /* And a file that was not there when the watch started has appeared,
         * even if the monitor called it CHANGED rather than CREATED. */
        job->existed = true;
        watch_emit(job, "Created", path);
    } else {
        job->existed = true;
        watch_emit(job, name, path);
    }

    g_free(path);
}

static JSValue sys_watch_stop(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv, int magic,
                              JSValue *func_data)
{
    int32_t id;
    if (JS_ToInt32(ctx, &id, func_data[0]))
        return JS_EXCEPTION;

    for (GList *l = watch_jobs; l; l = l->next) {
        WatchJob *job = l->data;
        if (job->id != id)
            continue;

        /*
         * Stopped from inside its own callback: the frame below is still going
         * to read this job, and it is also inside the monitor's own signal
         * emission -- so cancelling and unreffing the monitor here would pull
         * the ground out from under GLib as well. Mark it, and let that frame
         * do it.
         *
         * The watch stops reporting either way: the mark is read before
         * anything else can arrive, since both live on the same main loop.
         */
        if (job->calling) job->dead = true;
        else              watch_job_free(job);

        break;                           /* stopping twice is not an error */
    }
    return JS_UNDEFINED;
}

static JSValue sys_file_watch(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    if (argc < 2 || !JS_IsFunction(ctx, argv[1]))
        return JS_ThrowTypeError(ctx,
            "File.Watch(path, (event, path) => ...) needs a path and a function");

    const char *path = bta_file_path(ctx, argv[0], "File.Watch");
    if (!path)
        return JS_EXCEPTION;

    GFile  *file  = g_file_new_for_path(path);
    GError *error = NULL;
    /* WATCH_MOVES, because a rename over the file is how most editors save. */
    GFileMonitor *monitor = g_file_monitor(file, G_FILE_MONITOR_WATCH_MOVES,
                                           NULL, &error);
    g_object_unref(file);

    if (!monitor) {
        JSValue e = bta_throw_text(ctx, "cannot watch %s: %s", path,
                                   bta_gerror_text(error));
        g_clear_error(&error);
        JS_FreeCString(ctx, path);
        return e;
    }

    WatchJob *job = g_new0(WatchJob, 1);
    job->ctx     = ctx;
    job->cb      = JS_DupValue(ctx, argv[1]);
    job->monitor = monitor;
    job->id      = watch_next_id++;
    job->existed = g_file_test(path, G_FILE_TEST_EXISTS);
    watch_jobs   = g_list_prepend(watch_jobs, job);

    g_signal_connect(monitor, "changed", G_CALLBACK(on_file_changed), job);

    JSValue out = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, out, "Path", JS_NewString(ctx, path));

    JSValue id = JS_NewInt32(ctx, job->id);
    JS_SetPropertyStr(ctx, out, "Stop",
                      JS_NewCFunctionData(ctx, sys_watch_stop, 0, 0, 1, &id));
    JS_FreeValue(ctx, id);

    JS_FreeCString(ctx, path);
    return out;
}

static JSValue sys_file_delete(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "File.Delete(path) needs a path");

    const char *path = bta_file_path(ctx, argv[0], "File.Delete");
    if (!path)
        return JS_EXCEPTION;

    /* `false`: a path that is not there has always been a refusal here, while
     * the `.part` cleanup is the caller for which gone is success. */
    bool ok = bta_graceful_fs_remove(path, false) == 0;
    JSValue e = ok ? JS_UNDEFINED
                   : bta_throw_text(ctx, "cannot delete %s", path);
    JS_FreeCString(ctx, path);
    return e;
}

/*
 * File.Trash(path) -- the desktop's undo for "I did not mean that".
 *
 * Deleting is the one operation with no way back, and every file manager on
 * every desktop answers that the same way: the file goes to the trash and the
 * person decides later. A program that offers *Delete* and means `unlink` is
 * offering something harsher than the desktop it runs on.
 *
 * It is not always there, and this says so rather than quietly deleting: a
 * trash lives on the filesystem the file is on, so a project on tmpfs, on a
 * stick or on a share may have none. **The caller decides what to do about
 * that** -- the IDE deletes and says which of the two happened -- because a
 * `Trash` that silently unlinks would be the one thing this is for, gone.
 *
 * A folder goes whole, children and all, which is what GIO does and what the
 * desktop does.
 */
static JSValue sys_file_trash_in(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv, GCancellable *cancel)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "File.Trash(path) needs a path");

    const char *path = bta_file_path(ctx, argv[0], "File.Trash");
    if (!path)
        return JS_EXCEPTION;

    GFile  *file  = g_file_new_for_path(path);
    GError *error = NULL;
    JSValue e     = JS_UNDEFINED;

    if (!g_file_trash(file, cancel, &error))
        e = bta_throw_text(ctx, "cannot trash %s: %s", path,
                           bta_gerror_text(error));

    g_clear_error(&error);
    g_object_unref(file);
    JS_FreeCString(ctx, path);
    return e;
}
BTA_CANCEL_SCOPED(sys_file_trash, "File.Trash")

/* ------------------------------------------------------------------- Dir */

/*
 * Copying a folder is copying what is in it, one level at a time.
 *
 * GIO has no recursive copy -- `g_file_copy` is one file -- so this is the
 * walk, and it is here rather than in JS because the loop belongs next to the
 * primitive it repeats. Permissions are the toolkit's business, the same
 * bargain `File.Copy` makes.
 *
 * **A symbolic link inside the tree is copied as a link** (`cp -R`, `rsync
 * -a`), with its target as written. The walk used to follow them: a link to a
 * folder became a copy of that folder, and a `loop -> .` copied the tree
 * inside itself forty levels deep -- until the kernel stopped resolving the
 * chain -- and answered success: one file came out as 41 (2026-11-30). The
 * path the program named is followed, as `cp -RH` does: copying a linked
 * folder by name copies the folder. Where a link cannot be made --
 * `NOT_SUPPORTED` from GIO -- a link to a file is copied as the file and one
 * to a folder is left out, rather than walked into.
 *
 * **`FollowLinks` copies what each link points at** (`cp -RL`), for a copy
 * that has to stand on its own, such as a package: a link out of the tree
 * would arrive dangling. Following brings the loop back, so the walk keeps
 * the id of every folder on its way down, and one it is already inside is
 * refused with its path rather than copied forty times.
 */
typedef struct {
    bool       follow;   /* FollowLinks */
    GPtrArray *chain;    /* "id::file" of each folder being copied, root first */
    char      *loop_at;  /* the entry that led back into the chain */
} CopyWalk;

static bool copy_tree(CopyWalk *cw, GFile *src, GFile *dst, GCancellable *cancel,
                      GError **error, bool top)
{
    GFileType kind = g_file_query_file_type(
        src, top || cw->follow ? G_FILE_QUERY_INFO_NONE
                               : G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
        cancel);

    if (kind == G_FILE_TYPE_SYMBOLIC_LINK) {
        if (g_file_copy(src, dst, G_FILE_COPY_NOFOLLOW_SYMLINKS, cancel, NULL, NULL,
                        error))
            return true;
        if (!g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED))
            return false;
        g_clear_error(error);
        if (g_file_query_file_type(src, G_FILE_QUERY_INFO_NONE, cancel)
                == G_FILE_TYPE_DIRECTORY)
            return true;
        return g_file_copy(src, dst, G_FILE_COPY_NONE, cancel, NULL, NULL, error);
    }
    if (kind != G_FILE_TYPE_DIRECTORY)
        return g_file_copy(src, dst, G_FILE_COPY_NONE, cancel, NULL, NULL, error);

    /* Only a walk that follows can come back to where it is: a tree of real
     * folders has no cycle. */
    char *id = NULL;
    if (cw->follow) {
        GFileInfo *self = g_file_query_info(src, G_FILE_ATTRIBUTE_ID_FILE,
                                            G_FILE_QUERY_INFO_NONE, cancel, NULL);
        const char *sid = self ? g_file_info_get_attribute_string(
                                     self, G_FILE_ATTRIBUTE_ID_FILE) : NULL;
        id = g_strdup(sid);
        g_clear_object(&self);
        for (guint i = 0; id && i < cw->chain->len; i++) {
            if (strcmp(id, g_ptr_array_index(cw->chain, i)) == 0) {
                cw->loop_at = g_file_get_path(src);
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_WOULD_RECURSE,
                                    "a link leads back into the copy");
                g_free(id);
                return false;
            }
        }
    }

    if (!g_file_make_directory_with_parents(dst, cancel, error)) {
        /* Already there is not a failure: a caller copying into a tree it is
         * building will meet its own folders on the way down. */
        if (!g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_EXISTS)) {
            g_free(id);
            return false;
        }
        g_clear_error(error);
    }

    GFileEnumerator *walk = g_file_enumerate_children(
        src, G_FILE_ATTRIBUTE_STANDARD_NAME, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
        cancel, error);
    if (!walk) {
        g_free(id);
        return false;
    }
    if (id)
        g_ptr_array_add(cw->chain, id);     /* the chain owns it now */

    bool ok = true;
    for (;;) {
        GFileInfo *info = g_file_enumerator_next_file(walk, cancel, error);
        if (!info) {
            ok = (*error == NULL);      /* no more, or the walk itself failed */
            break;
        }

        GFile *from = g_file_get_child(src, g_file_info_get_name(info));
        GFile *to   = g_file_get_child(dst, g_file_info_get_name(info));

        ok = copy_tree(cw, from, to, cancel, error, false);

        g_object_unref(from);
        g_object_unref(to);
        g_object_unref(info);
        if (!ok)
            break;
    }

    if (id)
        g_ptr_array_remove_index(cw->chain, cw->chain->len - 1);
    g_object_unref(walk);
    return ok;
}

/* The real place of a path that may not be there yet: its nearest ancestor
 * that is, with the links in it resolved, and the rest as written. */
static char *real_place(const char *path)
{
    char *at = g_canonicalize_filename(path, NULL);

#ifndef G_OS_WIN32
    GString *rest = g_string_new(NULL);

    for (;;) {
        char *real = realpath(at, NULL);

        if (real) {
            g_free(at);
            at = g_strconcat(real, rest->str, NULL);
            free(real);
            break;
        }

        char *base = g_path_get_basename(at);
        char *up   = g_path_get_dirname(at);
        bool  top  = !strcmp(up, at);

        g_string_prepend(rest, base);
        g_string_prepend_c(rest, '/');
        g_free(base);
        g_free(at);
        at = up;
        if (top)
            break;
    }
    g_string_free(rest, TRUE);
#endif
    return at;
}

/* Whether `to` is `from` or somewhere inside it. */
static bool path_inside(const char *from, const char *to)
{
    char  *a = real_place(from), *b = real_place(to);
    GFile *fa = g_file_new_for_path(a), *fb = g_file_new_for_path(b);
    bool   in = g_file_equal(fa, fb) || g_file_has_prefix(fb, fa);

    g_object_unref(fa);
    g_object_unref(fb);
    g_free(a);
    g_free(b);
    return in;
}

static JSValue sys_dir_copy_in(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv, GCancellable *cancel)
{
    bool follow = false;

    /* Options read first, before anything is written. */
    if (argc > 2 && !JS_IsUndefined(argv[2])) {
        if (!JS_IsObject(argv[2]) || JS_IsFunction(ctx, argv[2]))
            return JS_ThrowTypeError(ctx, "Directory.Copy(from, to, options): the "
                                          "options are an object, like "
                                          "{ FollowLinks: true }");
        if (!bta_options_refuse(ctx, argv[2], "Directory", "Copy"))
            return JS_EXCEPTION;
        JSValue f = JS_GetPropertyStr(ctx, argv[2], "FollowLinks");
        int     b = JS_IsUndefined(f) ? 0 : JS_ToBool(ctx, f);
        JS_FreeValue(ctx, f);
        if (b < 0)
            return JS_EXCEPTION;
        follow = b > 0;
    }

    const char *from = argc > 0 ? bta_file_path(ctx, argv[0], "Directory.Copy") : NULL;
    const char *to   = argc > 1 ? bta_file_path(ctx, argv[1], "Directory.Copy") : NULL;

    if (!from || !to) {
        JS_FreeCString(ctx, from);
        JS_FreeCString(ctx, to);
        return JS_ThrowTypeError(ctx, "Directory.Copy(from, to) needs both paths");
    }

    JSValue e = JS_UNDEFINED;
    if (g_file_test(to, G_FILE_TEST_EXISTS)) {
        /* The same refusal `File.Copy` makes, and for more reason: merging a
         * tree into an existing one is a different operation nobody asked for. */
        e = bta_throw_text(ctx, "%s already exists", to);
    } else if (path_inside(from, to)) {
        /* It would meet its own copy on the way and copy that: 815 folders
         * deep, until the name was too long. */
        e = bta_throw_text(ctx, "cannot copy %s to %s: that is inside it", from, to);
    } else {
        GFile   *src   = g_file_new_for_path(from);
        GFile   *dst   = g_file_new_for_path(to);
        GError  *error = NULL;
        CopyWalk cw    = { follow, g_ptr_array_new_with_free_func(g_free), NULL };

        if (!copy_tree(&cw, src, dst, cancel, &error, true)) {
            if (cw.loop_at)
                e = bta_throw_text(ctx, "cannot copy %s to %s: %s leads back to a "
                                        "folder the copy is already in",
                                   from, to, cw.loop_at);
            else
                e = bta_throw_text(ctx, "cannot copy %s to %s: %s", from, to,
                                   bta_gerror_text(error));
        }
        g_clear_error(&error);
        g_free(cw.loop_at);
        g_ptr_array_unref(cw.chain);
        g_object_unref(src);
        g_object_unref(dst);
    }

    JS_FreeCString(ctx, from);
    JS_FreeCString(ctx, to);
    return e;
}
BTA_CANCEL_SCOPED(sys_dir_copy, "Directory.Copy")

/*
 * Two deletes: the recursive one can be the platform's or the force one.
 *
 * `Directory.Delete(path, [recursive])` follows .NET's
 * `Directory.Delete(path, recursive)`: an empty folder, or with `recursive`
 * true the folder and everything under it, and **platform-normal for the
 * recursive walk** -- a read-only file on Windows, or a folder without write
 * permission on POSIX, is refused. `Directory.DeleteTree` is the force
 * variant: it clears
 * read-only files on Windows and gives the owner write permission to the
 * folders on POSIX. The name says force, because a recursive delete behind an
 * innocent name is how a wrong path becomes a lost afternoon.
 */
/*
 * **On Windows the force verb takes a read-only file too**, as it is on Linux,
 * where what decides is the folder's permission and not the file's. `g_remove`
 * refuses one there, then tries `rmdir` on it and reports *that* failure --
 * "invalid argument" -- so the IDE's installer, whose payload carries MSYS2's
 * read-only `zoneinfo` files, wrote the setup and then threw while cleaning up,
 * naming the root and nothing under it. The bit is cleared just before the
 * file goes, and only for a file this walk is about to delete anyway.
 */
static bool delete_entry(GFile *file, GCancellable *cancel, GError **error,
                         bool force)
{
    char *path = g_file_get_path(file);

    if (!path) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                            "not a local file");
        return false;
    }

#ifdef G_OS_WIN32
    if (force) {
        gunichar2 *wide = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
        if (wide) {
            DWORD attrs = GetFileAttributesW(wide);
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY))
                SetFileAttributesW(wide, attrs & ~FILE_ATTRIBUTE_READONLY);
            g_free(wide);
        }
    }
#else
    (void)force;
#endif

    /* **The walk waits out a held file too**, as `File.Delete` does: the
     * installer's cleanup runs just after the setup was written, while the
     * scanner is still reading it. `g_file_delete` failed at once there, so
     * the delete gave the refusal the helper exists to end. The cancellable
     * cuts the wait short, and the errno is put back into a `GError` the
     * caller's sentence knows. */
    bool ok = bta_graceful_fs_remove_cancellable(path, false, cancel) == 0;
    int  e  = errno;

    if (!ok) {
        if (e == ECANCELED)
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                "the delete was cancelled");
        else
            g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(e),
                        "%s", bta_errno_text(e));
    }
    g_free(path);
    return ok;
}

#ifndef G_OS_WIN32
/*
 * **The POSIX half of the force verb.** Unlinking a child needs write and
 * execute on its folder, not write on the child; a folder with mode 0555 --
 * read and enter, no write -- makes every child fail, however writable the
 * children are. Add the owner's write bit before walking. `chattr +i` and
 * macOS's `uchg` are not this: they stop even the owner, and are left to the
 * platform's refusal.
 */
static void make_dir_writable(GFile *dir)
{
    char   *path = g_file_get_path(dir);
    GStatBuf st;

    if (!path)
        return;
    if (g_lstat(path, &st) == 0 && S_ISDIR(st.st_mode) && !(st.st_mode & S_IWUSR))
        g_chmod(path, (st.st_mode & 07777) | S_IWUSR);
    g_free(path);
}
#else
static void make_dir_writable(GFile *dir)
{
    (void)dir;
}
#endif

/* `failed` is set to the entry that could not go, so the sentence names it
 * rather than the folder the walk began at. `force` is `DeleteTree`'s: clear
 * read-only files on Windows and make folders writable on POSIX.
 *
 * **A symbolic link is deleted, never walked into**, as `rm -rf` does. The
 * walk used to enumerate through a link to a folder, so a tree holding a link
 * to somewhere else emptied *that* folder, and a link to its own parent
 * recursed until the path was too long -- found when `tests/widgets`, whose
 * `links/loop` points back at its scratch, could not remove the scratch
 * (2026-11-30). `Directory.Files` already stopped at a linked folder. */
static bool delete_tree(GFile *dir, GCancellable *cancel, GError **error,
                        char **failed, bool force)
{
    if (cancel && g_cancellable_set_error_if_cancelled(cancel, error))
        return false;

    GFileType kind = g_file_query_file_type(dir, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                            cancel);
    GFileEnumerator *walk = NULL;

    if (kind == G_FILE_TYPE_DIRECTORY) {
        if (force)
            make_dir_writable(dir);
        walk = g_file_enumerate_children(
            dir, G_FILE_ATTRIBUTE_STANDARD_NAME, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
            cancel, error);
    }

    /* Not a folder -- a file, a link, or a folder that cannot be listed: deleting
     * the entry is the whole of the job, and its refusal is the one reported. */
    if (!walk) {
        g_clear_error(error);
        if (delete_entry(dir, cancel, error, force))
            return true;
        if (failed && !*failed)
            *failed = g_file_get_path(dir);
        return false;
    }

    bool ok = true;
    for (;;) {
        GFileInfo *info = g_file_enumerator_next_file(walk, cancel, error);
        if (!info) {
            ok = (*error == NULL);
            break;
        }

        GFile *child = g_file_get_child(dir, g_file_info_get_name(info));
        ok = delete_tree(child, cancel, error, failed, force);

        g_object_unref(child);
        g_object_unref(info);
        if (!ok)
            break;
    }

    g_object_unref(walk);
    if (!ok)
        return false;

    /* **The directory goes through `delete_entry` too**, not `g_file_delete`:
     * that is where the force verb clears the read-only bit, for folders as
     * well as files. A read-only empty folder was refused at the end of the
     * walk while every file under it had been cleared. */
    if (delete_entry(dir, cancel, error, force))
        return true;
    if (failed && !*failed)
        *failed = g_file_get_path(dir);
    return false;
}

/* The error shape both recursive verbs answer with, so Delete and DeleteTree
 * name the same entry when they fail for the same reason. */
static JSValue dir_delete_tree_at(JSContext *ctx, const char *path,
                                  GCancellable *cancel, bool force)
{
    if (!g_file_test(path, G_FILE_TEST_IS_DIR)) {
        /* A file handed to a recursive delete is a path that was computed
         * wrong, and taking it would be doing the wrong thing quietly. */
        return bta_throw_text(ctx, "%s is not a folder", path);
    }

    GFile  *dir    = g_file_new_for_path(path);
    GError *error  = NULL;
    char   *failed = NULL;
    JSValue e      = JS_UNDEFINED;

    if (!delete_tree(dir, cancel, &error, &failed, force)) {
        if (failed && strcmp(failed, path) != 0)
            e = bta_throw_text(ctx, "cannot delete %s: %s could not be deleted: %s",
                               path, failed, bta_gerror_text(error));
        else
            e = bta_throw_text(ctx, "cannot delete %s: %s", path,
                               bta_gerror_text(error));
    }
    g_free(failed);
    g_clear_error(&error);
    g_object_unref(dir);
    return e;
}

/*
 * Delete(path, [recursive], [cancellable]) -- .NET's shape. The second
 * argument is a boolean and nothing else: `Directory.Delete(path, true)` used
 * to ignore the `true`, delete an empty folder by luck and refuse a tree as
 * "not empty", which is the worst answer for a person arriving from .NET.
 */
static JSValue sys_dir_delete_in(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv, GCancellable *cancel)
{
    const char *path = argc > 0 ? bta_file_path(ctx, argv[0], "Directory.Delete") : NULL;
    if (!path)
        return JS_ThrowTypeError(ctx, "Directory.Delete(path) needs a path");

    if (argc > 2) {
        JS_FreeCString(ctx, path);
        return JS_ThrowTypeError(ctx, "Directory.Delete(path, [recursive], "
                                      "[cancellable]) takes a path, an optional "
                                      "recursive, and a Cancellable last");
    }

    bool recursive = false;
    if (argc > 1 && !JS_IsUndefined(argv[1])) {
        if (!JS_IsBool(argv[1])) {
            JS_FreeCString(ctx, path);
            return JS_ThrowTypeError(ctx, "Directory.Delete: recursive is true "
                                          "or false");
        }
        recursive = JS_ToBool(ctx, argv[1]) > 0;
    }

    JSValue e;
    if (recursive) {
        e = dir_delete_tree_at(ctx, path, cancel, false);
    } else {
        GError *cancelled = NULL;

        if (cancel && g_cancellable_set_error_if_cancelled(cancel, &cancelled)) {
            e = bta_throw_text(ctx, "cannot delete %s: %s", path,
                               bta_gerror_text(cancelled));
            g_clear_error(&cancelled);
        } else {
            bool ok = g_rmdir(path) == 0;
            e = ok ? JS_UNDEFINED
                   : bta_throw_text(ctx, "cannot delete %s: %s", path,
                                    bta_errno_text(errno));
        }
    }

    JS_FreeCString(ctx, path);
    return e;
}
BTA_CANCEL_SCOPED(sys_dir_delete, "Directory.Delete")

static JSValue sys_dir_delete_tree_in(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv, GCancellable *cancel)
{
    const char *path = argc > 0 ? bta_file_path(ctx, argv[0], "Directory.DeleteTree") : NULL;
    if (!path)
        return JS_ThrowTypeError(ctx, "Directory.DeleteTree(path) needs a path");

    JSValue e = dir_delete_tree_at(ctx, path, cancel, true);

    JS_FreeCString(ctx, path);
    return e;
}
BTA_CANCEL_SCOPED(sys_dir_delete_tree, "Directory.DeleteTree")


static JSValue sys_dir_list_in(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv, GCancellable *cancel)
{
    const char *path = argc > 0 ? bta_file_path(ctx, argv[0], "Directory.List") : NULL;
    if (!path)
        return JS_ThrowTypeError(ctx, "Directory.List(path) needs a path");

    /* Optional glob, e.g. Directory.List(dir, "*.js"). */
    const char *pattern = argc > 1 && JS_IsString(argv[1])
                              ? bta_file_path(ctx, argv[1], "Directory.List") : NULL;

    GFile           *dir    = g_file_new_for_path(path);
    GError          *err    = NULL;
    GFileEnumerator *walk   = g_file_enumerate_children(
        dir, G_FILE_ATTRIBUTE_STANDARD_NAME, G_FILE_QUERY_INFO_NONE,
        cancel, &err);

    g_object_unref(dir);
    if (!walk) {
        JSValue e = bta_throw_text(ctx, "cannot list %s: %s", path,
                                   bta_gerror_text(err));
        g_clear_error(&err);
        JS_FreeCString(ctx, path);
        JS_FreeCString(ctx, pattern);
        return e;
    }

    GPatternSpec *spec  = pattern ? g_pattern_spec_new(pattern) : NULL;
    GPtrArray    *names = g_ptr_array_new_with_free_func(g_free);
    bool          failed = false;

    for (;;) {
        GFileInfo *info = g_file_enumerator_next_file(walk, cancel, &err);

        if (!info) {
            if (err)
                failed = true;      /* cancelled, or the read broke off */
            break;
        }

        const char *name = g_file_info_get_name(info);

        if (name && (!spec || g_pattern_spec_match_string(spec, name)))
            g_ptr_array_add(names, g_strdup(name));
        g_object_unref(info);
    }
    g_file_enumerator_close(walk, cancel, NULL);
    g_object_unref(walk);
    if (spec)
        g_pattern_spec_free(spec);

    /*
     * **A read that broke off throws, and says why.**  `g_dir_read_name` used
     * to end such a listing quietly, as if the folder held fewer names; the
     * enumerator that replaced it (it takes a cancellable) reports the
     * error, and the first version threw a fixed "unreadable" and dropped the
     * reason -- an I/O error, a share that went away -- on the floor.
     */
    if (failed) {
        JSValue e = bta_throw_text(ctx, "cannot list %s: %s", path,
                                   g_cancellable_is_cancelled(cancel)
                                       ? "cancelled" : bta_gerror_text(err));
        g_clear_error(&err);
        g_ptr_array_unref(names);
        JS_FreeCString(ctx, path);
        JS_FreeCString(ctx, pattern);
        return e;
    }

    g_ptr_array_sort_values(names, (GCompareFunc)g_strcmp0);

    JSValue arr = JS_NewArray(ctx);
    for (guint i = 0; i < names->len; i++)
        JS_SetPropertyUint32(ctx, arr, i, JS_NewString(ctx, names->pdata[i]));

    g_ptr_array_unref(names);
    JS_FreeCString(ctx, path);
    JS_FreeCString(ctx, pattern);
    return arr;
}
BTA_CANCEL_SCOPED(sys_dir_list, "Directory.List")

static JSValue sys_dir_make(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    const char *path = argc > 0 ? bta_file_path(ctx, argv[0], "Directory.Make") : NULL;
    if (!path)
        return JS_ThrowTypeError(ctx, "Directory.Make(path) needs a path");

    bool    ok = g_mkdir_with_parents(path, 0755) == 0;
    JSValue e  = ok ? JS_UNDEFINED
                    : bta_throw_text(ctx, "cannot create %s", path);
    JS_FreeCString(ctx, path);
    return e;
}

/*
 * Directory.Files(path, [pattern | options]) and Directory.Folders(...).
 *
 * `List` answers what is in one directory, as names, and every caller that
 * wanted more had to build the rest itself: join each name to its directory,
 * ask whether it is a directory, and recurse.  That walk was written by hand
 * three times in the tools of this repository alone -- once to find sources
 * newer than the binary, once to find every `.form`, once to gather every icon
 * of a theme -- which is three chances to get the symlink case wrong.
 *
 * So: **full paths, filtered, and as deep as asked.**
 *
 *   Directory.Files(dir)                          every file in it
 *   Directory.Files(dir, "*.form")                filtered by name
 *   Directory.Files(dir, { Pattern: "*.c", Recursive: true })
 *   Directory.Folders(dir, { Recursive: true })
 *
 * Sorted at each level and depth-first, so two runs list the same tree in the
 * same order -- a walk whose order depends on the filesystem makes a diff of
 * its output useless.
 *
 * **A symlinked directory is listed and not entered.** `find` and Python's
 * `os.walk` both default to this, and for the same reason: a link into a parent
 * is a loop, and an icon theme full of them would be walked forever.  A symlink
 * to a *file* is an ordinary file -- icon themes are largely built out of those,
 * and not counting them would answer a question nobody asked.
 */
static int dir_info_cmp(const void *a, const void *b)
{
    GFileInfo *ia = (GFileInfo *)a;
    GFileInfo *ib = (GFileInfo *)b;

    return g_strcmp0(g_file_info_get_name(ia), g_file_info_get_name(ib));
}

/*
 * False when the walk was cancelled -- or, for the folder asked about
 * (`error` given), when it cannot be read at all: that is a refusal with a
 * reason, not an empty folder.  A folder met on the way down that cannot be
 * read is skipped (`error` NULL), which is the bargain `Files` makes.
 */
static bool dir_walk(const char *root, GPatternSpec *spec, bool recursive,
                     bool want_dirs, GPtrArray *out, GCancellable *cancel,
                     GError **error)
{
    GFile  *dir      = g_file_new_for_path(root);
    GError *open_err = NULL;
    GFileEnumerator *walk = g_file_enumerate_children(
        dir,
        G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE ","
        G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK,
        G_FILE_QUERY_INFO_NONE, cancel, &open_err);

    g_object_unref(dir);
    if (!walk) {
        bool cancelled = g_cancellable_is_cancelled(cancel);

        if (!cancelled && error) {
            g_propagate_error(error, open_err);
            return false;
        }
        g_clear_error(&open_err);
        return !cancelled;                      /* on the way down: skipped */
    }

    GError   *err     = NULL;
    GPtrArray *entries = g_ptr_array_new_with_free_func(g_object_unref);

    for (;;) {
        GFileInfo *info = g_file_enumerator_next_file(walk, cancel, &err);

        if (!info)
            break;
        g_ptr_array_add(entries, info);
    }
    bool cancelled = g_cancellable_is_cancelled(cancel) ||
                     (err && g_error_matches(err, G_IO_ERROR,
                                             G_IO_ERROR_CANCELLED));
    g_file_enumerator_close(walk, cancel, NULL);
    g_object_unref(walk);

    if (cancelled) {
        g_clear_error(&err);
        g_ptr_array_unref(entries);
        return false;
    }
    /* The folder asked about broke off part-way: what was read is not the
     * folder, so it is refused with the reason, as `List` refuses it.  One
     * met on the way down keeps what it gave -- a corner, not the answer. */
    if (err && error) {
        g_propagate_error(error, err);
        g_ptr_array_unref(entries);
        return false;
    }
    g_clear_error(&err);

    g_ptr_array_sort_values(entries, dir_info_cmp);

    bool ok = true;

    for (guint i = 0; i < entries->len && ok; i++) {
        GFileInfo *info = g_ptr_array_index(entries, i);
        const char *name = g_file_info_get_name(info);
        bool  is_dir  = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY;
        bool  is_link = g_file_info_get_is_symlink(info);

        char *full = g_build_filename(root, name, NULL);

        if (is_dir == want_dirs &&
            (!spec || g_pattern_spec_match_string(spec, name)))
            g_ptr_array_add(out, g_strdup(full));

        if (recursive && is_dir && !is_link)
            ok = dir_walk(full, spec, recursive, want_dirs, out, cancel, NULL);

        g_free(full);
    }
    g_ptr_array_unref(entries);
    return ok;
}

static JSValue sys_dir_walk(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv, int magic)
{
    GCancellable *cancel;

    if (!bta_cancellable_arg(ctx, &argc, argv, 1,
                             magic ? "Directory.Folders" : "Directory.Files", &cancel))
        return JS_EXCEPTION;

    /* A bare string is the pattern; only an object is the options. */
    if (argc > 1 && JS_IsObject(argv[1]) &&
        !bta_options_refuse(ctx, argv[1], "Directory",
                            magic ? "Folders" : "Files"))
        return JS_EXCEPTION;

    const char *path = argc > 0 ? bta_file_path(ctx, argv[0], magic ? "Directory.Folders" : "Directory.Files") : NULL;
    if (!path)
        return JS_ThrowTypeError(ctx, magic ? "Directory.Folders(path) needs a path"
                                            : "Directory.Files(path) needs a path");

    /* A bare string is the pattern, an object is the options: the short form is
     * what most calls are, and it does not have to carry a key to say so. */
    const char *pattern   = NULL;
    bool        recursive = false;

    if (argc > 1 && JS_IsString(argv[1])) {
        pattern = JS_ToCString(ctx, argv[1]);
    } else if (argc > 1 && JS_IsObject(argv[1])) {
        JSValue p = JS_GetPropertyStr(ctx, argv[1], "Pattern");
        if (JS_IsString(p))
            pattern = JS_ToCString(ctx, p);
        JS_FreeValue(ctx, p);

        JSValue r = JS_GetPropertyStr(ctx, argv[1], "Recursive");
        recursive = JS_ToBool(ctx, r) > 0;
        JS_FreeValue(ctx, r);
    }

    if (!g_file_test(path, G_FILE_TEST_IS_DIR)) {
        JSValue e = JS_ThrowPlainError(ctx, "cannot list %s: not a directory",
                                       path);
        JS_FreeCString(ctx, path);
        JS_FreeCString(ctx, pattern);
        return e;
    }

    GPatternSpec *spec  = pattern ? g_pattern_spec_new(pattern) : NULL;
    GPtrArray    *found = g_ptr_array_new_with_free_func(g_free);
    GError       *err   = NULL;
    BtaCancelScope sc;
    bool          ok    = dir_walk(path, spec, recursive, magic != 0, found,
                                    bta_cancel_scope(ctx, cancel, &sc), &err);

    bta_cancel_scope_end(&sc);

    /* The folder asked about could not be read: the same refusal `List`
     * makes, where this used to answer `[]` -- an empty folder's answer. */
    if (!ok) {
        g_ptr_array_unref(found);
        if (spec)
            g_pattern_spec_free(spec);
        JSValue e = err
            ? bta_throw_text(ctx, "cannot list %s: %s", path,
                             bta_gerror_text(err))
            : JS_ThrowPlainError(ctx, "%s: cancelled",
                                 magic ? "Directory.Folders"
                                       : "Directory.Files");
        g_clear_error(&err);
        JS_FreeCString(ctx, path);
        JS_FreeCString(ctx, pattern);
        return e;
    }

    JSValue arr = JS_NewArray(ctx);
    for (guint i = 0; i < found->len; i++)
        JS_SetPropertyUint32(ctx, arr, i, JS_NewString(ctx, found->pdata[i]));

    g_ptr_array_unref(found);
    if (spec)
        g_pattern_spec_free(spec);
    JS_FreeCString(ctx, path);
    JS_FreeCString(ctx, pattern);
    return arr;
}

/* ------------------------------------------------------------------ Exec */

/*
 * A running child process.  The JS callbacks are strong references held from
 * C -- the collector cannot see them -- so every exit path must free them,
 * including runtime teardown while the child is still alive.
 */
#ifdef G_OS_WIN32
/*
 * The Windows control channel is a named pipe, because Windows has no
 * descriptor 3 and `g_subprocess_launcher_take_fd` is Unix-only.  The server
 * end lives in this process; the child opens the name passed in
 * BINTANA_CONTROL_PIPE and writes one line at a time.  The thread exists
 * because a pipe HANDLE has no GLib pollable stream -- the same reason the
 * terminal has a reader thread.
 */
typedef struct {
    gint     refs;
    HANDLE   pipe;
    HANDLE   thread;
    char    *name_utf8;
    wchar_t *name_w;
    GMutex   lock;
    bool     closing;
    int      job_id;
} ExecControl;

typedef struct {
    int   job_id;
    char *line;     /* NULL is end of the control stream */
} ExecControlEvent;
#endif

typedef struct {
    JSContext        *ctx;
    JSValue           on_line;
    JSValue           on_exit;
    /* The handle Exec handed back, so what becomes of the child can be written
     * on it: `Running` and `ExitCode` are answers a caller reads *after* the
     * job itself is gone, which rules out asking the job. */
    JSValue           handle;
    GSubprocess      *proc;
    GDataInputStream *out;
    /* NULL unless stderr is its own pipe.  On Windows it is always a pipe --
     * GLib's STDERR_MERGE loses it there -- so `split` says whether the lines
     * are told apart; `err` being non-NULL only says a pipe was made. */
    GDataInputStream *err;
    bool              split;
    /*
     * The third stream, and the way back.
     *
     * `control` is descriptor 3 in the child on Unix; on Windows it is a named
     * pipe (`control_win`).  It is read here a line at a time, for a child
     * that speaks a protocol as well as printing: stdout is what it says to a
     * person and this is what it says to a program. `in` is its stdin, which
     * is what `Write` writes to. Both NULL unless asked for.
     */
    GDataInputStream *control;
#ifdef G_OS_WIN32
    ExecControl      *control_win;
#endif
    JSValue           on_control;
    GOutputStream    *in;
    GCancellable     *cancel;
    bool              eof;       /* stdout drained */
    bool              err_eof;   /* stderr drained, or there is no second pipe */
    bool              reaped;    /* process exited */
    /*
     * The control stream ended, or stopped being waited for.  A child's last
     * protocol lines are in the pipe when it exits, and the exit and stdout's
     * end can be dispatched before the read that would deliver them -- so the
     * end of the run waits for this too, but only `linger` long: a grandchild
     * holding descriptor 3 must not keep the run alive (testExecControlLate).
     */
    bool              ctl_eof;
    guint             linger;
#ifdef G_OS_WIN32
    /* The child's job object: Windows' spelling of its process group, so
     * `Stop`, `Kill` and `Timeout` reach what it started, the way `killpg`
     * does on POSIX. NULL when the assignment was refused. */
    HANDLE            win_job;
#endif
    int               status;
    /* Ours, not the system's: the handle Exec hands back names the job by this
     * and never by the pid, so a Kill after the child is gone finds nothing
     * instead of finding whoever inherited its number. */
    int               id;
    /* The child's pid, which is also its process group -- see exec_child_setup.
     * Kept as a number because that is what killpg takes. */
    pid_t             pid;
    /*
     * The hang guard, in two stages: `guard` asks the child to end and `force`
     * makes it.  Zero when not armed, and **removed in exec_job_free**, which
     * every exit path goes through -- a source left pending on a freed job is
     * the one way this feature could crash.
     */
    guint             guard;
    guint             force;
    unsigned          kill_after;   /* ms between the two stages */
    bool              timed_out;    /* the guard fired, so a nonzero status is ours */
    /* `Write`'s lines not yet in the pipe, oldest first (GBytes*), and whether
     * one is in flight -- see exec_write. */
    GQueue            unwritten;
    bool              writing;
    /* `CloseInput` asked: the pipe is closed once everything queued is out,
     * which is what lets a filter see EOF. */
    bool              close_input;
} ExecJob;

static GList *exec_jobs;   /* ExecJob*, live children */
static int    exec_next_id = 1;

#ifdef G_OS_WIN32
/* Only the Windows control thread asks for a job by id. */
static ExecJob *exec_find(int id)
{
    for (GList *l = exec_jobs; l; l = l->next) {
        ExecJob *job = l->data;

        if (job->id == id)
            return job;
    }
    return NULL;
}

static void exec_control_close(ExecControl *control);
static void exec_control_unref(ExecControl *control);
#endif

static void exec_job_free(ExecJob *job)
{
    exec_jobs = g_list_remove(exec_jobs, job);

    /*
     * Every read still armed is told it was cancelled, which is how it knows
     * the job it was handed is gone.  Not only teardown's concern: a job ends
     * when stdout drains and the child is reaped, and the **control** read is
     * still armed then -- descriptor 3 ending is not the child ending -- so
     * a last debugger event racing the exit, or a grandchild holding the
     * descriptor, completed that read into freed memory.  Exit 139 on CI.
     */
    g_cancellable_cancel(job->cancel);

    /* Before anything else: a guard that fires on a freed job reads memory that
     * is gone, and it fires on a timer nobody is watching. */
    if (job->guard)
        g_source_remove(job->guard);
    if (job->force)
        g_source_remove(job->force);
    if (job->linger)
        g_source_remove(job->linger);
#ifdef G_OS_WIN32
    /* Closing the handle ends nothing (no KILL_ON_JOB_CLOSE): a job reported
     * is over, and one torn down with the runtime keeps running, as on POSIX. */
    if (job->win_job)
        CloseHandle(job->win_job);
#endif

    JS_FreeValue(job->ctx, job->on_line);
    JS_FreeValue(job->ctx, job->on_control);
    g_clear_object(&job->control);
#ifdef G_OS_WIN32
    if (job->control_win) {
        exec_control_close(job->control_win);
        exec_control_unref(job->control_win);
    }
#endif
    JS_FreeValue(job->ctx, job->on_exit);
    JS_FreeValue(job->ctx, job->handle);
    /* The line in flight is not in this queue: its operation holds it, and is
     * cancelled above with everything else. */
    g_queue_clear_full(&job->unwritten, (GDestroyNotify)g_bytes_unref);
    g_clear_object(&job->out);
    g_clear_object(&job->err);
    g_clear_object(&job->proc);
    g_clear_object(&job->cancel);
    g_free(job);
}

static void exec_maybe_finish(ExecJob *job);

/* How long a finished run still listens to its control stream.  The child is
 * reaped, so whatever it wrote there is already in the pipe and arrives within
 * a turn or two of the loop; what is still open after this is a grandchild's. */
#define EXEC_CONTROL_LINGER 250

static gboolean on_exec_linger(gpointer data)
{
    ExecJob *job = data;
    job->linger  = 0;
    job->ctl_eof = true;
    exec_maybe_finish(job);
    return G_SOURCE_REMOVE;
}

/*
 * Finish only once every pipe and the process are done, so no output is
 * reported after the exit callback.
 *
 * **On Windows too: a run is over when its output is, not on a clock.** It
 * used to be reported 250 ms after the reap when a pipe was still open, because
 * a grandchild holding it could not be reached. Reads are main-loop time and,
 * on Windows, GIO thread-pool time, so that cut a living child's output: a line
 * callback taking 5 ms got 64 of 200 lines, and inside `tests/widgets` an owed
 * EOF late by 250-750 ms left `testPlugin` and `testLibrary` reading
 * `undefined` (measured 2026-11-12). The grandchild is reachable now -- the
 * child runs in a job object, see `exec_job_signal` -- so Windows waits like
 * POSIX, and `Timeout`, `Stop` and `Kill` are what end a run nothing else
 * ends. Asking the pipe instead (`PeekNamedPipe`) is not an option: GLib's
 * pipe handles are synchronous, Windows serialises their I/O, and the peek
 * blocked the main thread 29.6 s behind a worker's `ReadFile`.
 */
static void exec_maybe_finish(ExecJob *job)
{
    if (!job->eof || !job->err_eof || !job->reaped)
        return;

    /* The control stream is not the run ending, but what the child said on it
     * before it ended is owed: the debugger's last logpoints were dropped on a
     * loaded machine when the exit was dispatched first.  Wait for its end, a
     * bounded while. */
    bool has_control = job->control != NULL;
#ifdef G_OS_WIN32
    if (job->control_win)
        has_control = true;
#endif
    if (has_control && !job->ctl_eof) {
        if (!job->linger)
            job->linger = g_timeout_add(EXEC_CONTROL_LINGER, on_exec_linger, job);
        return;
    }

    /* Written before the callback runs, so a handler asking the handle what
     * happened is answered rather than told the child is still running. */
    if (JS_IsObject(job->handle)) {
        JS_SetPropertyStr(job->ctx, job->handle, "Running", JS_FALSE);
        JS_SetPropertyStr(job->ctx, job->handle, "ExitCode",
                          JS_NewInt32(job->ctx, job->status));
    }

    if (JS_IsFunction(job->ctx, job->on_exit)) {
        JSValue arg = JS_NewInt32(job->ctx, job->status);
        JSValue r   = JS_Call(job->ctx, job->on_exit, JS_UNDEFINED, 1, &arg);
        if (JS_IsException(r))
            bta_dump_error(job->ctx);
        JS_FreeValue(job->ctx, r);
        JS_FreeValue(job->ctx, arg);
        bta_drain_jobs(JS_GetRuntime(job->ctx));
    }
    exec_job_free(job);
}

#ifdef G_OS_WIN32
static ExecControl *exec_control_ref(ExecControl *control)
{
    g_atomic_int_inc(&control->refs);
    return control;
}

static void exec_control_unref(ExecControl *control)
{
    if (!g_atomic_int_dec_and_test(&control->refs))
        return;
    g_free(control->name_utf8);
    g_free(control->name_w);
    g_mutex_clear(&control->lock);
    g_free(control);
}

static void exec_control_event_free(gpointer data)
{
    ExecControlEvent *event = data;

    g_free(event->line);
    g_free(event);
}

static gboolean exec_control_dispatch(gpointer data)
{
    ExecControlEvent *event = data;
    ExecJob          *job   = exec_find(event->job_id);

    if (!job)
        return G_SOURCE_REMOVE;

    if (event->line) {
        if (JS_IsFunction(job->ctx, job->on_control)) {
            JSContext *ctx = job->ctx;
            JSValue    fn  = JS_DupValue(ctx, job->on_control);
            JSValue    arg = JS_NewString(ctx, event->line);
            JSValue    r   = JS_Call(ctx, fn, JS_UNDEFINED, 1,
                                     (JSValueConst *)&arg);

            if (JS_IsException(r))
                bta_dump_error(ctx);
            JS_FreeValue(ctx, r);
            JS_FreeValue(ctx, arg);
            JS_FreeValue(ctx, fn);
        }
    } else {
        job->ctl_eof = true;
        exec_maybe_finish(job);
    }
    return G_SOURCE_REMOVE;
}

/* Called from the reader thread: the job itself is only touched on the main
 * loop, and by id, so a line posted just as the job ends finds no job and is
 * dropped. */
static void exec_control_post(ExecControl *control, const char *line)
{
    g_mutex_lock(&control->lock);
    bool closing = control->closing;
    g_mutex_unlock(&control->lock);

    if (closing)
        return;

    ExecControlEvent *event = g_new0(ExecControlEvent, 1);

    event->job_id = control->job_id;
    event->line   = line ? g_strdup(line) : NULL;
    g_idle_add_full(G_PRIORITY_DEFAULT, exec_control_dispatch, event,
                    exec_control_event_free);
}

static DWORD WINAPI exec_control_reader(LPVOID data)
{
    ExecControl *control = data;
    GString     *line    = g_string_new(NULL);
    char         buffer[4096];

    if (!ConnectNamedPipe(control->pipe, NULL) &&
        GetLastError() != ERROR_PIPE_CONNECTED)
        goto done;

    for (;;) {
        DWORD read = 0;

        if (!ReadFile(control->pipe, buffer, sizeof(buffer), &read, NULL) ||
            read == 0)
            break;
        for (DWORD i = 0; i < read; i++) {
            if (buffer[i] == '\n') {
                exec_control_post(control, line->str);
                g_string_truncate(line, 0);
            } else if (buffer[i] != '\r') {
                g_string_append_c(line, buffer[i]);
            }
        }
    }
    if (line->len)
        exec_control_post(control, line->str);

done:
    g_string_free(line, TRUE);
    exec_control_post(control, NULL);
    exec_control_unref(control);
    return 0;
}

static void exec_control_close(ExecControl *control)
{
    g_mutex_lock(&control->lock);
    if (control->closing) {
        g_mutex_unlock(&control->lock);
        return;
    }
    control->closing = true;
    g_mutex_unlock(&control->lock);

    /* A thread blocked in ConnectNamedPipe is woken by connecting to it once:
     * the client closes immediately, the thread reads end of file and exits.
     * CancelSynchronousIo is for the read half, and the wait keeps the pipe
     * and the thread handles valid while it does. */
    if (control->thread && control->name_w) {
        HANDLE dummy = CreateFileW(control->name_w, GENERIC_WRITE, 0, NULL,
                                   OPEN_EXISTING, 0, NULL);

        if (dummy != INVALID_HANDLE_VALUE)
            CloseHandle(dummy);
    }
    if (control->thread)
        CancelSynchronousIo(control->thread);
    if (control->thread)
        WaitForSingleObject(control->thread, 5000);

    if (control->pipe != INVALID_HANDLE_VALUE) {
        DisconnectNamedPipe(control->pipe);
        CloseHandle(control->pipe);
        control->pipe = INVALID_HANDLE_VALUE;
    }
    if (control->thread) {
        CloseHandle(control->thread);
        control->thread = NULL;
    }
}

static ExecControl *exec_control_new(GSubprocessLauncher *launcher,
                                     char **error)
{
    static gint sequence;
    int   number = g_atomic_int_add(&sequence, 1);
    char *utf8   = g_strdup_printf("\\\\.\\pipe\\bintana-exec-%lu-%d",
                                   (unsigned long)GetCurrentProcessId(),
                                   number);
    wchar_t *wide = g_utf8_to_utf16(utf8, -1, NULL, NULL, NULL);

    *error = NULL;
    if (!wide) {
        *error = g_strdup("the pipe name is not valid UTF-8");
        g_free(utf8);
        return NULL;
    }

    HANDLE pipe = CreateNamedPipeW(
        wide,
        PIPE_ACCESS_INBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT |
            PIPE_REJECT_REMOTE_CLIENTS,
        1, 0, 65536, 0, NULL);

    if (pipe == INVALID_HANDLE_VALUE) {
        *error = g_strdup_printf("CreateNamedPipe failed with Windows error %lu",
                                 (unsigned long)GetLastError());
        g_free(wide);
        g_free(utf8);
        return NULL;
    }

    ExecControl *control = g_new0(ExecControl, 1);

    control->refs      = 1;
    control->pipe      = pipe;
    control->name_utf8 = utf8;
    control->name_w    = wide;
    g_mutex_init(&control->lock);

    /* The child finds it by name.  A named pipe and not an inheritable handle:
     * GSubprocess does not promise which handles reach the child, and a number
     * is not a path a program written for another platform can be handed. */
    g_subprocess_launcher_setenv(launcher, "BINTANA_CONTROL_PIPE", utf8, TRUE);
    return control;
}

static bool exec_control_start(ExecControl *control, int job_id)
{
    control->job_id = job_id;
    control->thread = CreateThread(NULL, 0, exec_control_reader,
                                   exec_control_ref(control), 0, NULL);
    if (!control->thread) {
        exec_control_unref(control);
        return false;
    }
    return true;
}
#endif /* G_OS_WIN32 */

/*
 * Ending a child, which is two verbs on Unix and one on Windows.
 *
 * POSIX: SIGTERM or SIGKILL to the child's whole group, falling back to the
 * process alone when the group is already gone -- which it can be, with the
 * leader exited and only what it started left.
 *
 * Windows: **there is no asking.** `Stop()` and `Kill()` both terminate,
 * because the platform has no SIGTERM for a process that is not looking at a
 * console window, and a program that offers a graceful stop it cannot deliver
 * is worse than one that says it cannot. What is terminated is the child's job
 * object (`exec_job_signal`), Windows' process group; this function is the
 * fallback for a child the job assignment refused, and reaches only it.
 */
static void exec_signal_group(GSubprocess *proc, pid_t pid, bool force)
{
#ifdef G_OS_WIN32
    (void)force;
    if (proc)
        g_subprocess_force_exit(proc);
#else
    int sig = force ? SIGKILL : SIGTERM;

    if (pid <= 0)
        return;
    if (killpg(pid, sig) != 0)
        kill(pid, sig);
#endif
}

#ifdef G_OS_WIN32
/*
 * A Windows process group, for what reaches what a child started: `Exec`'s
 * `Timeout`, `Stop` and `Kill`, and `Exec.Wait`'s timeout.  A job object is the
 * Windows spelling of a process group: assigning the child to it is what makes
 * `TerminateJobObject` take its children too.  The child is assigned just after
 * it starts -- GSubprocess cannot start it suspended -- so a grandchild started
 * in that instant escapes it.  A process already in a job that does not allow
 * nesting refuses the assignment; the caller keeps its old road then.
 */
static HANDLE exec_win_job_open(pid_t pid)
{
    if (pid <= 0)
        return NULL;

    HANDLE job = CreateJobObjectW(NULL, NULL);
    if (!job)
        return NULL;

    HANDLE proc = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE,
                              (DWORD)pid);
    if (!proc) {
        CloseHandle(job);
        return NULL;
    }
    if (!AssignProcessToJobObject(job, proc)) {
        CloseHandle(proc);
        CloseHandle(job);
        return NULL;
    }
    CloseHandle(proc);
    return job;
}

static bool exec_win_job_kill(HANDLE job)
{
    if (!job)
        return false;
    return TerminateJobObject(job, 1) != 0;
}
#endif

/*
 * The second stage: what nothing can decline.  The group and not the process,
 * for the reason exec_child_setup exists -- a child is usually a wrapper, and
 * signalling only the wrapper leaves what it started running.
 */
/*
 * Signalling a job, which is not over when its leader is.
 *
 * A job ends when stdout drains *and* the child is reaped, and a grandchild
 * that inherited the pipe -- `sh -c "server & echo up"` -- keeps it open after
 * the shell has exited. Every verb here used to stop at `reaped`, so `Timeout`,
 * `Stop()` and `Kill()` all did nothing to a job that was still very much
 * running: the exit callback never came and a console program never ended,
 * while `Exec.Wait`'s own timeout did kill the group.
 *
 * Reaped, the **group** is still signalled and the pid is not: a process
 * group keeps its id while any member is alive, and a pipe still open says one
 * is, so `killpg` reaches the grandchild and cannot reach a stranger. What must
 * not happen is the `kill(pid)` fallback `exec_signal_group` has for a leader
 * whose group is gone -- that pid may be somebody else's by now.
 *
 * Answers whether there was anything left to signal.
 */
static bool exec_job_signal(ExecJob *job, bool force)
{
    if (job->pid <= 0)
        return false;
#ifdef G_OS_WIN32
    /* The job object is the group: terminating it takes the child and
     * everything it started, before the reap and after it -- a grandchild
     * holding the pipe is still in the job. Without one (the assignment was
     * refused) there is only the child to end. */
    if (job->win_job) {
        if (job->reaped && job->eof && job->err_eof)
            return false;             /* over in all but the callback */
        return exec_win_job_kill(job->win_job);
    }
#endif
    if (!job->reaped) {
        exec_signal_group(job->proc, job->pid, force);
        return true;
    }
    if (job->eof && job->err_eof)
        return false;                 /* over in all but the callback */
#ifdef G_OS_WIN32
    return false;                     /* no job object to reach the grandchild */
#else
    return killpg(job->pid, force ? SIGKILL : SIGTERM) == 0;
#endif
}

static gboolean on_exec_force(gpointer data)
{
    ExecJob *job = data;

    job->force = 0;
    exec_job_signal(job, true);
    return G_SOURCE_REMOVE;
}

/*
 * The first stage: asked to end, and told on the handle that it was.
 *
 * `TimedOut` is the half that makes this worth having in the runtime rather than
 * in every caller: without it a guard leaves an exit status that looks like an
 * ordinary failure, and whoever wants to say "timed out" has to keep a flag of
 * its own -- which is exactly the bookkeeping the test runner had.
 */
static gboolean on_exec_guard(gpointer data)
{
    ExecJob *job = data;

    job->guard = 0;
    if (!exec_job_signal(job, false))
        return G_SOURCE_REMOVE;

    job->timed_out = true;
    if (JS_IsObject(job->handle))
        JS_SetPropertyStr(job->ctx, job->handle, "TimedOut", JS_TRUE);

    /* Zero means do not wait at all: SIGTERM and SIGKILL together, for a caller
     * that has no use for a graceful ending. */
    if (job->kill_after == 0)
        return on_exec_force(job);

    job->force = g_timeout_add(job->kill_after, on_exec_force, job);
    return G_SOURCE_REMOVE;
}

static void exec_read_next(ExecJob *job, GDataInputStream *from);

static void on_exec_line(GObject *src, GAsyncResult *res, gpointer user_data)
{
    ExecJob *job = user_data;
    GError  *err = NULL;
    gsize    len = 0;

    /* The read is finished **before the job is touched**: a cancelled read is
     * how a freed job says so (`exec_job_free` cancels), and asking the job
     * which pipe this was first would read the freed memory anyway.  The
     * membership check behind it is the belt: a read that had already
     * completed when the cancel came is still answered cancelled by GTask,
     * and the check costs a walk of a list that holds a handful. */
    GDataInputStream *stream = G_DATA_INPUT_STREAM(src);
    /* **As bytes.** The `_utf8` reading answers NULL for a line that is not
     * UTF-8, which below is the end of the stream: one Latin-1 name in a
     * listing lost the rest of the output, and a child with more to say blocked
     * on a pipe nobody read. `JS_NewStringLen` puts U+FFFD for what is not
     * text, as `Exec.Wait` does. */
    char *line = g_data_input_stream_read_line_finish(stream, res, &len, &err);

    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)
        || !g_list_find(exec_jobs, job)) {
        g_clear_error(&err);
        g_free(line);
        return;   /* the job is gone: the run ended, or the runtime did */
    }
    g_clear_error(&err);

    /* Which pipe answered.  The stream itself says so, which is why nothing has
     * to be allocated to carry it: the two reads are told apart by the object
     * the callback is already given. */
    bool       is_err_pipe = job->err && stream == job->err;
    bool       is_err      = job->split && is_err_pipe;
    bool       is_ctl      = job->control && stream == job->control;
    JSContext *ctx    = job->ctx;   /* outlives the job, which a handler may end */

    if (!line) {
        /* The control stream ending is not the child ending: it closes when the
           program stops speaking the protocol, and what says the run is over is
           still stdout draining and the process being reaped. */
        if (is_ctl) {
            job->ctl_eof = true;
            exec_maybe_finish(job);
            return;
        }
        if (is_err_pipe)
            job->err_eof = true;
        else
            job->eof = true;
        exec_maybe_finish(job);
        return;
    }

    if (is_ctl) {
        if (JS_IsFunction(ctx, job->on_control)) {
            /* Held for the call: ending the job inside it frees the job's. */
            JSValue fn  = JS_DupValue(ctx, job->on_control);
            JSValue arg = JS_NewStringLen(ctx, line, len);
            JSValue r   = JS_Call(ctx, fn, JS_UNDEFINED, 1,
                                  (JSValueConst *)&arg);
            if (JS_IsException(r))
                bta_dump_error(ctx);
            JS_FreeValue(ctx, r);
            JS_FreeValue(ctx, arg);
            JS_FreeValue(ctx, fn);
        }
        g_free(line);
        if (g_list_find(exec_jobs, job))   /* see below */
            exec_read_next(job, stream);
        return;
    }

    if (JS_IsFunction(ctx, job->on_line)) {
        /* The second argument only exists when the streams were kept apart:
         * with them merged there is no honest answer to "which was this",
         * and inventing "out" for a line that came from stderr would be one.
         * On Windows both pipes exist even when merged, so `split` and not
         * `err` is what decides. */
        JSValue argv[2] = { JS_NewStringLen(ctx, line, len), JS_UNDEFINED };
        if (job->split)
            argv[1] = JS_NewString(ctx, is_err ? "err" : "out");
        JSValue fn = JS_DupValue(ctx, job->on_line);
        JSValue r  = JS_Call(ctx, fn, JS_UNDEFINED,
                             job->split ? 2 : 1, (JSValueConst *)argv);
        if (JS_IsException(r))
            bta_dump_error(ctx);
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, argv[0]);
        JS_FreeValue(ctx, argv[1]);
        JS_FreeValue(ctx, fn);
    }
    g_free(line);

    /* The job can end inside the handler -- a nested loop the handler spins, or
     * a runtime call that drains jobs -- so it is asked again before the next
     * read. `Printer.Send` used to be the example here and is asynchronous now;
     * nothing in this runtime spins the default context itself, and the check
     * is what keeps that from being an assumption. */
    if (g_list_find(exec_jobs, job))
        exec_read_next(job, stream);
}

static void exec_read_next(ExecJob *job, GDataInputStream *from)
{
    g_data_input_stream_read_line_async(from, G_PRIORITY_DEFAULT,
                                        job->cancel, on_exec_line, job);
}

static void on_exec_done(GObject *src, GAsyncResult *res, gpointer user_data)
{
    ExecJob *job = user_data;
    GError  *err = NULL;

    if (!g_subprocess_wait_finish(G_SUBPROCESS(src), res, &err)) {
        if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            g_clear_error(&err);
            return;
        }
        g_clear_error(&err);
    }

    job->status = g_subprocess_get_if_exited(job->proc)
                      ? g_subprocess_get_exit_status(job->proc) : -1;
    job->reaped = true;
    exec_maybe_finish(job);
}

/*
 * How long the caller will wait, and how long after that it stops asking.
 *
 * Two stages and not one, because a well-behaved program answers SIGTERM by
 * cleaning up after itself and that is worth waiting for: `xvfb-run` is a shell
 * script that takes its X server down when asked, and killing it outright leaves
 * the server orphaned to init -- which is the bug the process-group comment
 * below was written for, arriving from the other direction.  It is what
 * coreutils spells `timeout --kill-after`, and what the test runner wrote by
 * hand before this existed.
 *
 * Milliseconds, because `Timer` counts in milliseconds.  `KillAfter` defaults to
 * the five seconds the runner had chosen for the same reason.
 */
#define EXEC_KILL_AFTER 5000

static unsigned exec_millis(JSContext *ctx, JSValueConst opts, const char *key,
                            unsigned fallback)
{
    if (JS_IsUndefined(opts))
        return fallback;

    JSValue v = JS_GetPropertyStr(ctx, opts, key);
    unsigned out = fallback;

    if (JS_IsNumber(v)) {
        double ms = 0;
        /* Infallible: v is a number, so there is no conversion to fail and
         * no exception to raise. */
        JS_ToFloat64(ctx, &ms, v);
        /* Clamped, not cast: past what an unsigned holds the cast is
         * undefined, and Infinity must stay "effectively forever" rather
         * than become 0 -- which for KillAfter would mean "force at once",
         * the opposite of what was asked. */
        out = ms <= 0 ? 0
            : ms >= (double)G_MAXUINT ? G_MAXUINT
            : (unsigned)ms;
    }
    JS_FreeValue(ctx, v);
    return out;
}

/* Whether the caller asked for the two output streams apart. */
static bool exec_wants_split(JSContext *ctx, JSValueConst opts)
{
    if (JS_IsUndefined(opts))
        return false;

    JSValue v = JS_GetPropertyStr(ctx, opts, "Stderr");
    bool    split = false;

    if (JS_IsString(v)) {
        const char *how = JS_ToCString(ctx, v);
        split = how && !strcmp(how, "separate");
        JS_FreeCString(ctx, how);
    }
    JS_FreeValue(ctx, v);
    return split;
}

/*
 * `{ Directory, Environment, Stderr }`: where to start the child, what to change in the
 * environment it inherits -- a name with a value is set, a name with `null` is
 * removed, and everything else comes through untouched -- and whether its two
 * output streams are kept apart.
 *
 * A *whole* environment is deliberately not offered.  What a caller has is the
 * environment it got plus a change to it, and spelling that as a replacement
 * means writing out PATH, HOME and DISPLAY by hand in order to keep them --
 * three chances to lose one, for a case nobody has.
 */
static bool exec_apply_options(JSContext *ctx, JSValueConst opts,
                               GSubprocessLauncher *launcher)
{
    /*
     * **A getter that throws is the verb's error.**  `Directory`'s used to be
     * read, found not to be a string, and dropped with its exception still
     * pending: the child started in this process's folder and the error landed
     * on whatever called into JS next (reported 2026-11-14 from Linux). The
     * Windows lookahead in `exec_use_helper` consumes its own read; this one
     * is the one that reports.
     */
    JSValue dir = JS_GetPropertyStr(ctx, opts, "Directory");
    if (JS_IsException(dir))
        return false;
    if (JS_IsString(dir)) {
        const char *s = JS_ToCString(ctx, dir);
        if (!s) {
            JS_FreeValue(ctx, dir);
            return false;
        }
        g_subprocess_launcher_set_cwd(launcher, s);
        JS_FreeCString(ctx, s);
    }
    JS_FreeValue(ctx, dir);

    JSValue env = JS_GetPropertyStr(ctx, opts, "Environment");
    if (JS_IsException(env))
        return false;
    if (JS_IsObject(env)) {
        JSPropertyEnum *tab = NULL;
        uint32_t        len = 0;

        if (JS_GetOwnPropertyNames(ctx, &tab, &len, env,
                                   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) != 0) {
            JS_FreeValue(ctx, env);
            return false;
        }
        {
            for (uint32_t i = 0; i < len; i++) {
                const char *name = JS_AtomToCString(ctx, tab[i].atom);
                JSValue     v    = JS_GetProperty(ctx, env, tab[i].atom);

                /* An entry's getter that throws, or a name that cannot be
                 * spelled, is reported as itself -- not as "not text". */
                if (!name || JS_IsException(v)) {
                    JS_FreeCString(ctx, name);
                    JS_FreeValue(ctx, v);
                    JS_FreePropertyEnum(ctx, tab, len);
                    JS_FreeValue(ctx, env);
                    return false;
                }
                if (JS_IsNull(v) || JS_IsUndefined(v)) {
                    g_subprocess_launcher_unsetenv(launcher, name);
                } else {
                    const char *val = JS_ToCString(ctx, v);

                    /*
                     * **The verb says so when a value cannot become text.** The
                     * entry used to be skipped with the conversion's exception
                     * still pending, so the child started with an environment
                     * nobody asked for and the error landed on whatever called
                     * into JS next.
                     */
                    if (!val) {
                        JS_ThrowTypeError(ctx, "Exec: the value of the "
                                               "environment variable '%s' is not "
                                               "text", name);
                        JS_FreeCString(ctx, name);
                        JS_FreeValue(ctx, v);
                        JS_FreePropertyEnum(ctx, tab, len);
                        JS_FreeValue(ctx, env);
                        return false;
                    }
                    g_subprocess_launcher_setenv(launcher, name, val, TRUE);
                    JS_FreeCString(ctx, val);
                }
                JS_FreeCString(ctx, name);
                JS_FreeValue(ctx, v);
            }
            JS_FreePropertyEnum(ctx, tab, len);
        }
    }
    JS_FreeValue(ctx, env);
    return true;
}

/*
 * Every child leads a process group of its own.
 *
 * Which is what makes `Kill` mean what it says.  A child is often a wrapper --
 * `xvfb-run`, `make`, a shell one-liner -- and signalling only the wrapper
 * leaves what it started running: the test runner's hang guard killed
 * `xvfb-run` and left its X server behind, orphaned to init, once per timeout.
 * Signalling the group reaches all of it.
 *
 * It also stops a signal travelling the other way: a child in its own group
 * does not get the Ctrl-C meant for the program that started it.  The cost is a
 * child with no controlling terminal, which matters only to something
 * interactive -- and interactive is `Terminal`, which has a real pty.
 *
 * Runs between fork and exec, so nothing here may allocate or take a lock.
 *
 * **Unix only, and so is the call that installs it**: `g_subprocess_launcher_
 * set_child_setup` is part of GLib's Unix API and does not exist on Windows.
 * There the child is a Windows process in Windows' own group, which is
 * `exec_signal_group`'s problem and not one a `setsid` could solve.
 */
#ifndef G_OS_WIN32
/*
 * Descriptor 4 in the child, after `Control`'s 3: the child's own pid, written
 * back before it execs.
 *
 * **A job's group id must outlive its leader, and `GSubprocess` forgets it.**
 * `g_subprocess_get_identifier` answers NULL the moment GLib's worker reaps the
 * child, which for `sh -c "sleep 30 & echo up"` is a millisecond after the
 * spawn; under load the parent can lose that race, and then `Stop`, `Kill` and
 * `Timeout` could never reach the grandchild holding the output. The number is
 * in this pipe before the leader can exit, because the setup writes it before
 * exec.
 */
#define EXEC_PID_FD 4

static void exec_child_setup(gpointer user_data)
{
    int fd = GPOINTER_TO_INT(user_data);

    setsid();

    if (fd > 0) {
        pid_t   pid = getpid();
        ssize_t n;

        do {
            n = write(fd, &pid, sizeof pid);
        } while (n < 0 && errno == EINTR);
        close(fd);
    }
}

/*
 * The pid the child setup wrote, and a blocking read with a bound: it waits
 * for the child's first turn on a CPU, not for the child to end. `fd` is -1
 * when the pipe could not be made, and the caller then falls back to the
 * identifier for as long as GLib still has it.
 */
static pid_t exec_pid_from(int fd)
{
    pid_t   pid = 0;
    ssize_t n;

    if (fd < 0)
        return 0;

    do {
        n = read(fd, &pid, sizeof pid);
    } while (n < 0 && errno == EINTR);

    close(fd);
    return n == (ssize_t)sizeof pid ? pid : 0;
}
#endif

/*
 * Ask a child to stop, or make it.
 *
 * **Two verbs and no flag**: `Stop()` sends SIGTERM, which is a request a
 * well-behaved program answers by exiting, and `Kill()` sends SIGKILL, which
 * nothing can decline.  `Stop` is also what `Timer` calls ending a timer, so
 * the word means the same thing in both places.
 *
 * A boolean would have been worse than verbose here: .NET spells the same
 * handle's `Kill(true)` as *and everything it started*, and ours would have
 * meant *and harder* -- the same call, read by the same person, meaning two
 * different things.  What .NET puts behind that flag we do always: both signals
 * go to the child's whole process group (above).
 *
 * Both report whether there was still something to signal, because a child that
 * already exited is the ordinary case for a guard that fires late, not an
 * error.  The exit callback runs either way, with the status the exit really
 * had: a child stopped by a signal did not exit, so its status is -1 and the
 * difference between "failed" and "was stopped" is known to whoever stopped it.
 */
/*
 * Say something to a child.
 *
 * `Stop` and `Kill` are the two things that could be said to one before this,
 * and both of them end it.  What was missing was the ordinary thing: a child
 * that reads a line and answers -- a debugger, a compiler with a REPL, `sort`.
 *
 * A newline is added when there is not one, because a line is what the other
 * side is waiting on and a `Write` without one hangs both of them for a reason
 * that is invisible from either side.  It answers whether there was still a
 * child to write to, the way `Stop` and `Kill` do, so a caller that races the
 * exit gets `false` rather than an exception.
 */
/*
 * One line on its way into the child's stdin.
 *
 * The operation owns its bytes, because the job may be freed while it is in
 * flight -- the child ended, the runtime is closing -- and the cancel that
 * `exec_job_free` makes is answered on a later turn. The job pointer is only a
 * name to look up in `exec_jobs` when the answer comes, never dereferenced
 * before that.
 */
typedef struct {
    ExecJob *job;
    GBytes  *bytes;
} ExecWrite;

static void exec_write_next(ExecJob *job);

static void on_exec_written(GObject *src, GAsyncResult *res, gpointer user_data)
{
    ExecWrite *op  = user_data;
    GError    *err = NULL;
    gboolean   ok  = g_output_stream_write_all_finish(G_OUTPUT_STREAM(src), res,
                                                      NULL, &err);
    bool gone = g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)
                || !g_list_find(exec_jobs, op->job);
    ExecJob *job = op->job;

    g_clear_error(&err);
    g_bytes_unref(op->bytes);
    g_free(op);
    if (gone)
        return;

    job->writing = false;
    /* A pipe the child closed takes the rest of the queue with it: there is
     * nobody reading, and a line that cannot arrive is not worth holding. */
    if (!ok) {
        g_queue_clear_full(&job->unwritten, (GDestroyNotify)g_bytes_unref);
        return;
    }
    exec_write_next(job);
}

static void exec_write_next(ExecJob *job)
{
    if (job->writing || !job->in)
        return;

    if (g_queue_is_empty(&job->unwritten)) {
        if (job->close_input) {
            /*
             * Everything queued is in the child's hands, so the end of the pipe
             * can be said. The close is synchronous and cannot block: the pipe
             * is unbuffered and there is no operation in flight. `in` is
             * borrowed from the process, so it is dropped and not unref'd.
             */
            GError *error = NULL;

            g_output_stream_close(job->in, NULL, &error);
            g_clear_error(&error);
            job->in          = NULL;
            job->close_input = false;
        }
        return;
    }

    ExecWrite *op = g_new0(ExecWrite, 1);
    gsize      len = 0;
    const void *data;

    op->job   = job;
    op->bytes = g_queue_pop_head(&job->unwritten);
    data      = g_bytes_get_data(op->bytes, &len);

    job->writing = true;
    g_output_stream_write_all_async(job->in, data, len, G_PRIORITY_DEFAULT,
                                    job->cancel, on_exec_written, op);
}

static JSValue exec_write(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv, int magic,
                          JSValue *data)
{
    int32_t  id = 0;
    ExecJob *job;

    (void)this_val; (void)magic;
    JS_ToInt32(ctx, &id, data[0]);

    job = NULL;
    for (GList *l = exec_jobs; l; l = l->next) {
        ExecJob *j = l->data;
        if (j->id == id) {
            job = j;
            break;
        }
    }
    if (!job || !job->in || job->reaped)
        return JS_FALSE;

    const char *text = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!text)
        return JS_ThrowTypeError(ctx, "Write(text) needs text");

    char *line = g_str_has_suffix(text, "\n") ? g_strdup(text)
                                              : g_strdup_printf("%s\n", text);
    JS_FreeCString(ctx, text);

    /*
     * **Queued, and written by the main loop, never here.** It was a blocking
     * `g_output_stream_write_all` on the UI thread, and that is a deadlock with
     * any child that writes while it reads -- `cat`, `tr`, a JSON-RPC server:
     * once the child's stdout pipe fills (~64 KB) it stops reading its stdin,
     * our write blocks, and the reader that would drain its stdout is an
     * async callback on the very loop the write is holding. Measured: 300 KB
     * into `cat` hung for good. Now the lines go out one operation at a time,
     * in order, while the loop keeps reading. The pipe is unbuffered, so what
     * `write_all` hands over is in the child's hands without a flush.
     */
    g_queue_push_tail(&job->unwritten, g_bytes_new_take(line, strlen(line)));
    exec_write_next(job);

    return JS_TRUE;
}

/*
 * `CloseInput()` -- the end of the child's stdin, after what `Write` queued.
 *
 * Without it there is no way to tell a filter the input is over, which is what
 * `sort`, `wc`, `jq`, `git apply` and `patch` all wait for: the child reads
 * until EOF and answers, and a pipe that is never closed is a child that never
 * answers. It is queued behind the lines rather than closing on the spot --
 * closing first would drop them, which is the opposite of what a filter wants.
 */
static JSValue exec_close_input(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv, int magic,
                                JSValue *data)
{
    int32_t id = 0;
    JS_ToInt32(ctx, &id, data[0]);

    for (GList *l = exec_jobs; l; l = l->next) {
        ExecJob *job = l->data;

        if (job->id != id)
            continue;
        if (!job->in || job->reaped)
            return JS_FALSE;

        job->close_input = true;
        exec_write_next(job);
        return JS_TRUE;
    }
    return JS_FALSE;
}

static JSValue exec_signal(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv, int magic,
                           JSValue *data)
{
    int32_t id = 0;
    JS_ToInt32(ctx, &id, data[0]);

    for (GList *l = exec_jobs; l; l = l->next) {
        ExecJob *job = l->data;

        if (job->id != id)
            continue;
        /*
         * `Stop` asks and `Kill` makes -- where the platform has both.  On
         * Windows there is one ending, and `exec_signal_group` is where that
         * sentence lives.  A reaped leader with its pipe still held is signalled
         * through its group only, never its pid: see `exec_job_signal`.
         */
        return JS_NewBool(ctx, exec_job_signal(job, magic != 0));
    }
    return JS_FALSE;
}

/*
 * The argument list, as a NULL-terminated vector -- or NULL with an exception
 * pending, so a caller can hand the failure straight back.
 *
 * `who` names the call in the complaint: the two spellings of Exec share this,
 * and a message that says "Exec" for a failed `Exec.Wait` sends whoever reads it
 * to the wrong line.
 */
static GPtrArray *exec_build_argv(JSContext *ctx, JSValueConst list,
                                  const char *who)
{
    JSValue  lenv = JS_GetPropertyStr(ctx, list, "length");
    uint32_t n    = 0;
    JS_ToUint32(ctx, &n, lenv);
    JS_FreeValue(ctx, lenv);

    if (n == 0) {
        JS_ThrowTypeError(ctx, "%s: argv is empty", who);
        return NULL;
    }

    GPtrArray *args = g_ptr_array_new_with_free_func(g_free);
    for (uint32_t i = 0; i < n; i++) {
        JSValue     e = JS_GetPropertyUint32(ctx, list, i);
        const char *s = JS_ToCString(ctx, e);
        JS_FreeValue(ctx, e);
        if (!s) {
            g_ptr_array_unref(args);
            return NULL;
        }
        g_ptr_array_add(args, g_strdup(s));
        JS_FreeCString(ctx, s);
    }
    g_ptr_array_add(args, NULL);
    return args;
}

#ifdef G_OS_WIN32
/*
 * **The helper `Exec` starts its child through.**
 *
 * GSubprocess cannot pass `CREATE_NO_WINDOW`, and a console program started by
 * a GUI program gets a console window without it -- a `git` the IDE runs would
 * flash a window on every project, and so would any console tool a GTK
 * program started.  `bintana-exec.exe` is a GUI-subsystem program installed
 * beside this host: it starts the real command with that flag and the pipes
 * GSubprocess made, and returns its status.  See `bta_exec_win32.c`.
 */
static char *exec_win_helper(void)
{
    char *exe = bta_exe_path();

    if (!exe)
        return NULL;

    char *dir    = g_path_get_dirname(exe);
    char *helper = g_build_filename(dir, "bintana-exec.exe", NULL);

    g_free(exe);
    g_free(dir);
    if (g_file_test(helper, G_FILE_TEST_IS_EXECUTABLE))
        return helper;
    g_free(helper);
    return NULL;
}

/* The `Directory` option, when there is one: a relative command is looked up
 * where the child will start, not where this process happens to be. */
static char *exec_option_directory(JSContext *ctx, JSValueConst opts)
{
    if (JS_IsUndefined(opts) || JS_IsNull(opts))
        return NULL;

    JSValue     value = JS_GetPropertyStr(ctx, opts, "Directory");
    char       *dir   = NULL;
    const char *text  = JS_IsString(value) ? JS_ToCString(ctx, value) : NULL;

    if (text) {
        dir = g_strdup(text);
        JS_FreeCString(ctx, text);
    }
    JS_FreeValue(ctx, value);
    /* A getter that threw is consumed: this is a lookahead, and
     * `exec_apply_options` reads `Directory` again and throws what it finds
     * -- as `exec_custom_path` does for `Environment`. */
    if (JS_HasException(ctx))
        JS_FreeValue(ctx, JS_GetException(ctx));
    return dir;
}

/*
 * The `PATH` the call gives the child, when it gives one.  **Windows' variable
 * names are not case-sensitive**, so `Path` and `path` are the same variable
 * and are found here too; the last one listed wins, as it does in the block
 * the child gets.  `*custom` says whether there was one; the answer is NULL
 * when it unsets the variable (`null`), and `*usable` is false when a value is
 * not text -- the launcher refuses that one, with the sentence, a moment later.
 */
static char *exec_custom_path(JSContext *ctx, JSValueConst opts, bool *custom,
                              bool *usable)
{
    *custom = false;
    *usable = true;
    if (JS_IsUndefined(opts) || JS_IsNull(opts))
        return NULL;

    JSValue environment = JS_GetPropertyStr(ctx, opts, "Environment");
    char   *value       = NULL;

    if (JS_IsObject(environment) && !JS_IsArray(environment) &&
        !JS_IsFunction(ctx, environment)) {
        JSPropertyEnum *tab = NULL;
        uint32_t        len = 0;

        if (JS_GetOwnPropertyNames(ctx, &tab, &len, environment,
                                   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
            for (uint32_t i = 0; i < len; i++) {
                const char *name = JS_AtomToCString(ctx, tab[i].atom);
                bool        is_path = name && g_ascii_strcasecmp(name, "PATH") == 0;

                JS_FreeCString(ctx, name);
                if (!is_path)
                    continue;

                JSValue v = JS_GetProperty(ctx, environment, tab[i].atom);

                *custom = true;
                *usable = true;
                g_clear_pointer(&value, g_free);
                /* Converted as the launcher converts it, so both read the same
                 * PATH; `null` unsets it. */
                if (!JS_IsNull(v) && !JS_IsUndefined(v)) {
                    const char *text = JS_ToCString(ctx, v);

                    value   = text ? g_strdup(text) : NULL;
                    *usable = text != NULL;
                    JS_FreeCString(ctx, text);
                }
                JS_FreeValue(ctx, v);
            }
            JS_FreePropertyEnum(ctx, tab, len);
        }
    }
    /* A getter that threw is consumed here: this is only a lookahead, and the
     * launcher reads the same options again and reports what it finds. */
    if (JS_HasException(ctx)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        *usable = false;
    }
    JS_FreeValue(ctx, environment);
    return value;
}

/*
 * **A bare command, looked up on one PATH and nowhere else**, the way the
 * helper's `find_command` does and `_wspawnvp` did: each entry in order, the
 * name as written when it has an extension, then `.com`, `.exe`, `.bat`,
 * `.cmd`.  Not `g_find_program_in_path`, which on Windows searches the
 * application's folder, the current folder and System32 *before* PATH --
 * `CreateProcessW`'s order -- and so finds Windows' `sort` ahead of the one the
 * PATH names.  An empty entry is skipped: "the current folder" is POSIX's
 * reading of one, not Windows'.
 *
 * **A relative entry (`.`, `bin`) is read from where the child starts** --
 * `base`, the call's `Directory`, or this process's folder without one -- as
 * `execvp` reads it on Linux after the child's `chdir`.  The answer is
 * canonical and absolute, so the helper, which starts in `Directory`, runs the
 * file that was found and not another.  NULL when there is none.
 */
static char *exec_win_search(const char *path, const char *command,
                             const char *base)
{
    if (!path || !*path)
        return NULL;

    const char *extensions[5];
    guint       count = 0;

    if (strchr(command, '.'))
        extensions[count++] = "";
    extensions[count++] = ".com";
    extensions[count++] = ".exe";
    extensions[count++] = ".bat";
    extensions[count++] = ".cmd";

    char **dirs  = g_strsplit(path, ";", -1);
    char  *found = NULL;

    for (guint i = 0; dirs[i] && !found; i++) {
        char *dir = dirs[i];
        gsize n   = strlen(dir);

        if (n >= 2 && dir[0] == '"' && dir[n - 1] == '"') {
            dir[n - 1] = 0;
            dir++;
        }
        if (!*dir)
            continue;
        for (guint e = 0; e < count && !found; e++) {
            char *name      = g_strconcat(command, extensions[e], NULL);
            char *joined    = g_build_filename(dir, name, NULL);
            char *candidate = g_canonicalize_filename(joined, base);

            g_free(name);
            g_free(joined);
            if (g_file_test(candidate, G_FILE_TEST_IS_REGULAR))
                found = candidate;
            else
                g_free(candidate);
        }
    }
    g_strfreev(dirs);
    return found;
}

/* Is the command there at all?  A helper that cannot start something reports
 * an exit status; `Exec`'s contract says a missing command is an exception
 * before a job exists, so a command that is not there takes the direct road
 * and fails exactly as it always did. */
static bool exec_command_exists(const char *command, const char *directory)
{
    if (!command || !*command)
        return false;

    if (g_path_is_absolute(command) || strchr(command, G_DIR_SEPARATOR) ||
        strchr(command, '/')) {
        char *path = g_path_is_absolute(command)
            ? g_strdup(command)
            : g_build_filename(directory && *directory ? directory : ".",
                               command, NULL);
        bool exists = g_file_test(path, G_FILE_TEST_EXISTS);

        g_free(path);
        return exists;
    }

    char *found  = g_find_program_in_path(command);
    bool  exists = found != NULL;

    g_free(found);
    return exists;
}

/*
 * Puts the helper in front of the command, and answers false with an
 * exception thrown when there is no command to start.
 *
 * **A bare name is resolved here, on the PATH the child will have** -- the
 * call's own, spelled `PATH`, `Path` or any other way, or this process's --
 * and nowhere else: not the executable's folder, not the current one, not
 * System32 unless PATH names it, which is what `execvp` does on Linux.  A
 * name PATH does not have is `<verb> failed: no such file or directory`,
 * Linux's exception, instead of the helper's exit status 127, and the helper
 * never leaves the search to `CreateProcessW`, which would find Windows' own
 * `sort` in System32 for a PATH that has none.
 *
 * **The child still sees the name it was called by.**  The helper is handed
 * the resolved path as an argument of its own (`=C:\...\sh.exe`, before the
 * `+` arguments) and the name as the head of the command line, so `argv[0]`,
 * `$0` and `sys.argv[0]` read `sh` as they do on Linux.  A batch file is the
 * exception it always was: `cmd.exe` is handed its full path.
 */
static bool exec_use_helper(JSContext *ctx, JSValueConst opts, GPtrArray *args,
                            const char *verb)
{
    if (!args || args->len < 2)
        return true;

    const char *command  = g_ptr_array_index(args, 0);
    bool        bare     = !g_path_is_absolute(command) &&
                           !strchr(command, G_DIR_SEPARATOR) &&
                           !strchr(command, '/') && !strchr(command, ':');
    char       *resolved = NULL;

    if (bare) {
        bool  custom = false;
        bool  usable = true;
        char *path   = exec_custom_path(ctx, opts, &custom, &usable);

        if (!usable) {
            g_free(path);
            return true;            /* the launcher says what is wrong with it */
        }
        /* Where the child starts, which is what a relative entry is read
         * from: the call's `Directory`, itself read from here. */
        char *directory = exec_option_directory(ctx, opts);
        char *base      = directory && *directory
                              ? g_canonicalize_filename(directory, NULL)
                              : g_get_current_dir();

        g_free(directory);
        /* A `Directory` that is not there is the spawn's to refuse, with its
         * own sentence about the working directory: a lookup from it would
         * only say "no such file", which points at the wrong thing. */
        if (!g_file_test(base, G_FILE_TEST_IS_DIR)) {
            g_free(base);
            g_free(path);
            return true;
        }
        if (custom && path) {
            resolved = exec_win_search(path, command, base);
        } else if (custom) {
            /* PATH unset: the system's own folders, as `execvp` falls back to
             * its default path on Linux and `CreateProcessW` searches them. */
            const char *root = g_getenv("SystemRoot");
            char       *dirs = g_strdup_printf("%s\\System32;%s",
                                               root ? root : "C:\\Windows",
                                               root ? root : "C:\\Windows");

            resolved = exec_win_search(dirs, command, base);
            g_free(dirs);
        } else {
            resolved = exec_win_search(g_getenv("PATH"), command, base);
        }
        g_free(base);
        g_free(path);
        if (!resolved) {
            /* Word for word what GLib's spawn says on Linux, so a program
             * matching the sentence matches it on both. */
            JS_ThrowPlainError(ctx, "%s failed: no such file or directory", verb);
            return false;
        }
    } else {
        char *directory = exec_option_directory(ctx, opts);
        bool  exists    = exec_command_exists(command, directory);

        g_free(directory);
        if (!exists)
            return true;            /* the direct road fails as it always did */
    }

    char *helper = exec_win_helper();
    if (!helper) {
        g_free(resolved);
        return true;
    }

    /*
     * **Every argument travels with a `+` in front, which the helper takes
     * off.**  GLib's Windows spawn drops an empty argument on the way to its
     * own `gspawn` helper -- measured on 2.90 with and without this one:
     * `Exec.Wait(["cmd", "/c", "echo", "x", "", "y"])` printed `x y` -- so
     * `git commit -m ""` reached git one argument short.  A prefixed argument
     * is never empty, and the helper refuses one that lacks it.
     */
    for (guint i = 0; i + 1 < args->len; i++) {
        char *arg = g_ptr_array_index(args, i);

        args->pdata[i] = g_strconcat("+", arg, NULL);
        g_free(arg);
    }
    if (resolved) {
        g_ptr_array_insert(args, 0, g_strconcat("=", resolved, NULL));
        g_free(resolved);
    }
    g_ptr_array_insert(args, 0, helper);
    return true;
}
#else
static bool exec_use_helper(JSContext *ctx, JSValueConst opts, GPtrArray *args,
                            const char *verb)
{
    (void)ctx;
    (void)opts;
    (void)args;
    (void)verb;
    return true;
}
#endif

/*
 * The launcher both spellings of Exec start their child with: one pipe for
 * stdout, stderr either merged into it or on a pipe of its own, and a process
 * group of the child's own.
 *
 * The group is the same in both, and for `Exec.Wait` that took a second look.
 * A blocked caller cannot answer a Ctrl-C, so leaving the child in the caller's
 * group is tempting: the interrupt would then reach both, and the child would
 * not be orphaned by an escape hatch.  But it breaks the guard, and breaks it
 * into a hang.  A timeout that can only signal the direct child leaves a
 * wrapper's grandchild holding the write end of the pipe, so the read never sees
 * EOF and the wait that was supposed to end never does.  A guard that does not
 * guarantee an ending is worth less than an interrupt, so the group wins -- and
 * the honest consequence is that a `Wait` with no `Timeout` has no ending the
 * caller controls.
 */
/*
 * The third stream, when the caller asked for one.
 *
 * On Unix: a pipe whose writing end becomes descriptor 3 in the child, and
 * whose reading end this side keeps. Three, because 0, 1 and 2 are spoken for
 * and a protocol cannot share stdout with what the program prints: marking its
 * lines with a prefix would mean a program that prints the prefix breaks its
 * own tooling, silently. `-1` when no `Control` was given.
 *
 * On Windows: a named pipe created before the spawn, whose name travels in
 * `BINTANA_CONTROL_PIPE`; the server end is read by a thread because a pipe
 * HANDLE has no GLib pollable stream. The failure is an exception on both
 * platforms, because a callback accepted and never called is the silent
 * failure this whole runtime is written against.
 */
/*
 * The `Control` callback, read **once and before anything starts**: a
 * function, `JS_UNDEFINED` when there is none, or `JS_EXCEPTION` when its
 * getter threw -- which is the verb's error.  It used to be asked twice, once
 * whether there was one and again after the spawn for the value, and a getter
 * that threw left its exception pending while the child ran without the
 * stream (reported 2026-11-14).  The caller owns the answer.
 */
static JSValue exec_control_callback(JSContext *ctx, JSValueConst opts)
{
    if (JS_IsUndefined(opts))
        return JS_UNDEFINED;

    JSValue cb = JS_GetPropertyStr(ctx, opts, "Control");

    if (JS_IsException(cb) || JS_IsFunction(ctx, cb))
        return cb;
    JS_FreeValue(ctx, cb);
    return JS_UNDEFINED;
}

#ifndef G_OS_WIN32
static int exec_control_fd(JSContext *ctx, bool wanted,
                           GSubprocessLauncher *launcher)
{
    int ends[2];

    if (!wanted)
        return -1;

    /*
     * A refusal and not an absence.  `-1` here means *no Control was asked
     * for*, so returning it for a pipe that could not be made handed back a
     * child with the stream silently missing -- descriptor exhaustion (EMFILE)
     * losing the debugger's channel with nothing said.  `-2` is the failure
     * answer.
     */
    if (pipe(ends) != 0) {
        JS_ThrowPlainError(ctx, "Exec.Run: Control could not be opened: %s",
                           bta_errno_text(errno));
        return -2;
    }

    /* The launcher takes the writing end and closes it here after the spawn,
       which is what makes the child's descriptor 3 the only one left open on
       it -- and so what makes the reading end see an end of file when the
       child goes away. */
    g_subprocess_launcher_take_fd(launcher, ends[1], 3);
    return ends[0];
}
#endif

static GSubprocessLauncher *exec_launcher(JSContext *ctx, JSValueConst opts,
                                          bool split, int *pid_fd)
{
    /* **The first getter that throws is the verb's error.**  The caller reads
     * `Stderr`, `Timeout`, `KillAfter` and `Input` before this, and one of
     * them may have left its exception pending.  Ask now, before the options
     * below run getters of their own: applying `Directory` after a `Timeout`
     * throw used to replace the first error with the later one (2026-11-14).
     */
    if (JS_HasException(ctx))
        return NULL;
    /*
     * **stdin is always a pipe.** Without it a child inherits whatever the
     * parent had -- the terminal the IDE was started from -- which is a thing
     * no `Exec` caller wants and the reason `Write` had nowhere to write. A
     * child that reads stdin and is written nothing waits, which is what it did
     * before this too.
     */
    GSubprocessFlags flags = G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                             G_SUBPROCESS_FLAGS_STDIN_PIPE;

#ifdef G_OS_WIN32
    /* **STDERR_MERGE loses the child's stderr on Windows.** Measured with a
     * console child: the `Bintana error:` line was absent from `Output` with
     * the default and present in `Errors` with `Stderr: "separate"`.  Pipe
     * both streams and merge them in `on_exec_line` and `Exec.Wait` instead. */
    flags |= G_SUBPROCESS_FLAGS_STDERR_PIPE;
#else
    flags |= split ? G_SUBPROCESS_FLAGS_STDERR_PIPE
                   : G_SUBPROCESS_FLAGS_STDERR_MERGE;
    /*
     * **A bare name is looked up on the PATH the child is given**, the call's
     * own `Environment` one when it has one -- the rule Windows follows in
     * `exec_use_helper`.  Without the flag GSubprocess searched *this*
     * process's PATH: a tool that only the call's PATH named was "no such
     * file", and of two tools of one name the parent's ran.  GLib does the
     * search itself, so `argv[0]` stays the name the child was called by.
     * Since 2.72; the GTK floor (4.10) already needs a newer GLib.
     */
#if GLIB_CHECK_VERSION(2, 72, 0)
    flags |= G_SUBPROCESS_FLAGS_SEARCH_PATH_FROM_ENVP;
#endif
#endif

    GSubprocessLauncher *launcher = g_subprocess_launcher_new(flags);

    if (!JS_IsUndefined(opts) && !exec_apply_options(ctx, opts, launcher)) {
        g_object_unref(launcher);
        return NULL;               /* it threw on the way; that stands */
    }
    /* And anything the options above left is the caller's error too: a
     * launcher made under an exception is no use to it. */
    if (JS_HasException(ctx)) {
        g_object_unref(launcher);
        return NULL;
    }

    /*
     * The pid pipe, and `setsid()` with it: the child leads its own group so
     * `Stop`, `Kill` and `Timeout` reach what it started. Both belong to the
     * child setup, which is why the pipe is made here rather than by the
     * caller; `exec_pid_from` reads the number back after the spawn.
     */
#ifdef G_OS_WIN32
    *pid_fd = -1;
#else
    {
        int ends[2];

        *pid_fd = -1;
        if (pipe(ends) == 0) {
            /*
             * **The source and the target must differ.** `pipe()` hands back
             * the two lowest free descriptors, and the write end is fd 4 when
             * the table is as empty as a fresh process's -- which is GLib's
             * target too. Its child closes each source after `dup2`ing it, and
             * `dup2(4, 4)` is a no-op whose "source" it then closes, so the
             * setup would write to a closed descriptor and the parent would
             * read an end of file. A duplicate above the target keeps the two
             * apart whatever the table looks like.
             */
            int src = fcntl(ends[1], F_DUPFD, EXEC_PID_FD + 1);

            close(ends[1]);
            if (src >= 0) {
                g_subprocess_launcher_take_fd(launcher, src, EXEC_PID_FD);
                *pid_fd = ends[0];
            } else {
                close(ends[0]);
            }
        }
        g_subprocess_launcher_set_child_setup(
            launcher, exec_child_setup,
            GINT_TO_POINTER(*pid_fd >= 0 ? EXEC_PID_FD : 0), NULL);
    }
#endif

    return launcher;
}


static JSValue sys_exec(JSContext *ctx, JSValueConst this_val,
                        int argc, JSValueConst *argv)
{
    if (argc < 1 || !JS_IsArray(argv[0]))
        return JS_ThrowTypeError(ctx,
            "Exec.Run(argv, [options], onLine, onExit): argv must be an array");

    /* The options are optional and sit where a callback used to, so the two are
     * told apart by what they are: a function is a callback, an object is the
     * options.  Both spellings stay right, and neither needs a placeholder. */
    JSValueConst opts = JS_UNDEFINED;
    int          cb   = 1;
    if (argc > 1 && JS_IsObject(argv[1]) && !JS_IsFunction(ctx, argv[1])
        && !JS_IsArray(argv[1])) {
        opts = argv[1];
        cb   = 2;
    }
    if (!bta_options_refuse(ctx, opts, "Exec", "Run"))
        return JS_EXCEPTION;

    GPtrArray *args = exec_build_argv(ctx, argv[0], "Exec.Run");
    if (!args)
        return JS_EXCEPTION;
    if (!exec_use_helper(ctx, opts, args, "Exec.Run")) {
        g_ptr_array_unref(args);
        return JS_EXCEPTION;
    }

    /*
     * **Every option is read before anything starts**, so a getter that
     * throws is this call's error and not the next one's: `Stderr` here,
     * `KillAfter`, `Timeout` and `Control` too -- the last three used to be
     * read after the spawn, and their getters' exceptions were left pending
     * while the child ran on the defaults (reported 2026-11-14).
     * `exec_launcher` refuses when any of them threw.
     */
    bool     split      = exec_wants_split(ctx, opts);
    unsigned kill_after = exec_millis(ctx, opts, "KillAfter", EXEC_KILL_AFTER);
    unsigned timeout    = exec_millis(ctx, opts, "Timeout", 0);
    JSValue  control_cb = JS_HasException(ctx) ? JS_UNDEFINED
                                               : exec_control_callback(ctx, opts);

    if (JS_IsException(control_cb)) {
        g_ptr_array_unref(args);
        return JS_EXCEPTION;
    }

    int pid_fd = -1;
    GSubprocessLauncher *launcher = exec_launcher(ctx, opts, split, &pid_fd);
    if (!launcher) {
        JS_FreeValue(ctx, control_cb);
        g_ptr_array_unref(args);
        return JS_EXCEPTION;
    }
#ifdef G_OS_WIN32
    ExecControl *control_win = NULL;
    if (JS_IsFunction(ctx, control_cb)) {
        char *why = NULL;

        control_win = exec_control_new(launcher, &why);
        if (!control_win) {
            JS_ThrowPlainError(ctx, "Exec.Run: Control could not be opened: %s",
                               why ? why : "the control pipe could not be made");
            g_free(why);
            JS_FreeValue(ctx, control_cb);
            g_object_unref(launcher);
            g_ptr_array_unref(args);
            return JS_EXCEPTION;
        }
    }
#else
    int ctl_fd = exec_control_fd(ctx, JS_IsFunction(ctx, control_cb), launcher);

    /* Refused, and the refusal is the answer: see exec_control_fd. */
    if (ctl_fd == -2) {
        JS_FreeValue(ctx, control_cb);
        g_object_unref(launcher);
        g_ptr_array_unref(args);
        if (pid_fd >= 0)
            close(pid_fd);
        return JS_EXCEPTION;
    }
#endif

    GError      *err  = NULL;
    GSubprocess *proc = g_subprocess_launcher_spawnv(
        launcher, (const gchar * const *)args->pdata, &err);
    g_object_unref(launcher);
    g_ptr_array_unref(args);

    if (!proc) {
        JSValue e = JS_ThrowPlainError(ctx, "Exec.Run failed: %s",
                                       bta_gerror_text(err));
        g_clear_error(&err);
        JS_FreeValue(ctx, control_cb);
#ifdef G_OS_WIN32
        if (control_win) {
            exec_control_close(control_win);
            exec_control_unref(control_win);
        }
#else
        if (ctl_fd >= 0)
            close(ctl_fd);
        if (pid_fd >= 0)
            close(pid_fd);
#endif
        return e;
    }

    /*
     * The pid, from the child setup and not from GLib.
     *
     * `g_subprocess_get_identifier` answers NULL once GLib's worker has reaped
     * the child, which a fast leader can be before this line -- and then a
     * grandchild holding the output could never be signalled. The child writes
     * its pid before `exec`, so this read cannot lose that race; the identifier
     * stays as the fallback for a pipe that could not be made.
     */
#ifdef G_OS_WIN32
    const char *ident = g_subprocess_get_identifier(proc);
    pid_t       pid   = ident ? (pid_t)g_ascii_strtoll(ident, NULL, 10) : 0;
#else
    pid_t       pid   = exec_pid_from(pid_fd);

    if (pid <= 0) {
        const char *ident = g_subprocess_get_identifier(proc);

        pid = ident ? (pid_t)g_ascii_strtoll(ident, NULL, 10) : 0;
    }
#endif

    ExecJob *job = g_new0(ExecJob, 1);
    job->ctx     = ctx;
    job->proc    = proc;
    job->id      = exec_next_id++;
    job->pid     = pid;
#ifdef G_OS_WIN32
    job->win_job = exec_win_job_open(pid);
#endif
    job->cancel  = g_cancellable_new();
    job->split   = split;
    job->on_line = argc > cb     ? JS_DupValue(ctx, argv[cb])     : JS_UNDEFINED;
    job->on_exit = argc > cb + 1 ? JS_DupValue(ctx, argv[cb + 1]) : JS_UNDEFINED;
    job->out     = g_data_input_stream_new(g_subprocess_get_stdout_pipe(proc));
    /* Windows console programs write CRLF; the default LF-only reader left the
     * `\r` on every line, so every comparison in the suite grew one.  ANY is
     * the text answer on both systems -- LF, CRLF or a lone CR end a line. */
    g_data_input_stream_set_newline_type(job->out,
                                         G_DATA_STREAM_NEWLINE_TYPE_ANY);
    /* The pipe is there on Windows even when the streams are merged, because
     * GLib's merge loses it; on POSIX a merged job has no second pipe. */
    GInputStream *err_pipe = g_subprocess_get_stderr_pipe(proc);
    job->err = err_pipe ? g_data_input_stream_new(err_pipe) : NULL;
    if (job->err)
        g_data_input_stream_set_newline_type(job->err,
                                             G_DATA_STREAM_NEWLINE_TYPE_ANY);
    job->err_eof = job->err == NULL;
    job->in      = g_subprocess_get_stdin_pipe(proc);
    /* The callback read before the spawn, handed over: not asked again. */
    job->on_control = JS_UNDEFINED;
#ifdef G_OS_WIN32
    if (control_win) {
        job->control_win = control_win;
        job->on_control  = control_cb;
        control_cb       = JS_UNDEFINED;
    }
#else
    if (ctl_fd >= 0) {
        job->control    = g_data_input_stream_new(
            g_unix_input_stream_new(ctl_fd, TRUE));
        job->on_control = control_cb;
        control_cb      = JS_UNDEFINED;
    }
#endif
    JS_FreeValue(ctx, control_cb);

    job->kill_after = kill_after;

    exec_jobs = g_list_prepend(exec_jobs, job);

#ifdef G_OS_WIN32
    if (job->control_win &&
        !exec_control_start(job->control_win, job->id)) {
        /* The thread is the only way to read the pipe; without it there is
         * nothing honest to call.  Close it, and let the run finish. */
        exec_control_close(job->control_win);
        exec_control_unref(job->control_win);
        job->control_win = NULL;
        job->ctl_eof     = true;
        JS_FreeValue(ctx, job->on_control);
        job->on_control  = JS_UNDEFINED;
    }
#endif

    exec_read_next(job, job->out);
    if (job->err)
        exec_read_next(job, job->err);
    if (job->control)
        exec_read_next(job, job->control);
    g_subprocess_wait_async(proc, job->cancel, on_exec_done, job);

    /*
     * The handle: what the child is, and the two ways to end it.  It used to be
     * the pid as a string, which was a number to print and nothing to do -- and
     * a string for a number besides, where `Environment.ProcessId` next to it is
     * an integer.  **On Windows the id is `bintana-exec.exe`'s**, the head of
     * the group `Stop`/`Kill` act on; the program it started is its child.
     *
     * `Running` and `ExitCode` are written on it rather than asked of the job,
     * because the question outlives the job: the ordinary place to read an exit
     * code is after the child is gone, and by then there is nothing left to ask.
     */
    JSValue idv    = JS_NewInt32(ctx, job->id);
    JSValue handle = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, handle, "ProcessId", JS_NewInt32(ctx, (int32_t)pid));
    JS_SetPropertyStr(ctx, handle, "Running", JS_TRUE);
    JS_SetPropertyStr(ctx, handle, "ExitCode", JS_NULL);
    /* Always present, so a caller reads a boolean rather than telling `false`
     * from a key that is not there. */
    JS_SetPropertyStr(ctx, handle, "TimedOut", JS_FALSE);
    JS_SetPropertyStr(ctx, handle, "Stop",
                      JS_NewCFunctionData(ctx, exec_signal, 0, 0, 1, &idv));
    JS_SetPropertyStr(ctx, handle, "Kill",
                      JS_NewCFunctionData(ctx, exec_signal, 0, 1, 1, &idv));
    JS_SetPropertyStr(ctx, handle, "Write",
                      JS_NewCFunctionData(ctx, exec_write, 1, 0, 1, &idv));
    JS_SetPropertyStr(ctx, handle, "CloseInput",
                      JS_NewCFunctionData(ctx, exec_close_input, 0, 0, 1, &idv));
    JS_FreeValue(ctx, idv);

    job->handle = JS_DupValue(ctx, handle);

    /*
     * Armed last, because it writes on the handle: a `Timeout` shorter than the
     * spawn itself would otherwise fire against a handle that does not exist
     * yet.  A child already reaped needs no guard -- `/bin/true` can be gone by
     * this line.
     */
    if (timeout > 0 && !job->reaped)
        job->guard = g_timeout_add(timeout, on_exec_guard, job);

    return handle;
}

/*
 * What the blocking wait is waiting for: communicate's answer, or its failure.
 *
 * **Bytes and not `_utf8`**, which is a change and the reason for it is a NUL.
 * The utf8 spelling hands back a C string, so everything past the first NUL is
 * gone -- and a NUL is what the tools that have to be unambiguous separate
 * their answers with: `git status -z`, `find -print0`, `xargs -0`. A file name
 * with a space in it was readable and one in a list was not, silently, which is
 * the worst shape a bug can have.
 */
typedef struct {
    bool    done;
    GBytes *out;
    GBytes *errs;
    GError *err;
} ExecWaitState;

static void on_exec_wait_done(GObject *src, GAsyncResult *res, gpointer data)
{
    ExecWaitState *w = data;

    g_subprocess_communicate_finish(G_SUBPROCESS(src), res,
                                    &w->out, &w->errs, &w->err);
    w->done = true;
}

/* The two captured streams as one, for a child whose stderr was piped only so
 * that it would not be lost (Windows).  On POSIX a merged child has no second
 * pipe and this is never asked. */
static GBytes *exec_join_streams(GBytes *out, GBytes *errs)
{
    gsize         a = 0, b = 0;
    const guint8 *pa = out ? g_bytes_get_data(out, &a) : NULL;
    const guint8 *pb = errs ? g_bytes_get_data(errs, &b) : NULL;
    GByteArray   *ba = g_byte_array_sized_new(a + b);

    if (a)
        g_byte_array_append(ba, pa, a);
    if (b)
        g_byte_array_append(ba, pb, b);
    return g_byte_array_free_to_bytes(ba);
}

/* A captured stream as a string, NULs and all. */
static JSValue exec_captured(JSContext *ctx, GBytes *bytes)
{
    gsize       len  = 0;
    const char *data = bytes ? g_bytes_get_data(bytes, &len) : NULL;

    return JS_NewStringLen(ctx, data ? data : "", data ? len : 0);
}

/*
 * `{ Input }`: what the child reads, before its stdin is closed.
 *
 * Text or `Bytes` -- a patch, a list of lines, a document -- and it is what
 * makes `Exec.Wait(["sort"], { Input: text })` a filter. The child sees the end
 * of its input when the buffer is written and the pipe closed, which is what
 * communicate does; without a buffer the pipe is closed at once, which is what
 * it always did.
 *
 * Converted **before the child is spawned**: a value that cannot become text is
 * a refusal, and refusing after the spawn would leave a child running with
 * nothing to read.
 */
static bool exec_wait_input(JSContext *ctx, JSValueConst opts, GBytes **out)
{
    *out = NULL;
    if (!JS_IsObject(opts))
        return true;

    JSValue iv = JS_GetPropertyStr(ctx, opts, "Input");
    /* A getter that threw is the error, not a wrong type. */
    if (JS_IsException(iv))
        return false;
    if (JS_IsUndefined(iv) || JS_IsNull(iv)) {
        JS_FreeValue(ctx, iv);
        return true;
    }

    if (JS_IsString(iv)) {
        size_t      len = 0;
        const char *s   = JS_ToCStringLen(ctx, &len, iv);

        JS_FreeValue(ctx, iv);
        if (!s)
            return false;              /* it threw on the way; that stands */
        *out = g_bytes_new(s, len);
        JS_FreeCString(ctx, s);
        return true;
    }

    size_t         len = 0;
    const uint8_t *b   = bta_bytes_get(iv, &len);

    JS_FreeValue(ctx, iv);
    if (!b) {
        JS_ThrowTypeError(ctx, "Exec.Wait: Input is the text or Bytes to write "
                               "to the child");
        return false;
    }
    *out = g_bytes_new(b, len);
    return true;
}

/*
 * Iterate the private context until the communicate finishes or `ms` passes
 * (0 means no deadline).  **A loop with its own deadline, not a timeout
 * GSource**: on Windows a source attached after the context's first iteration
 * was not woken by its deadline -- a grace of five seconds waited until the
 * child's pipe closed thirty seconds later -- so the grace the caller asked for
 * did not exist.  There, `FALSE` and a millisecond of sleep is enough for a
 * context that only carries this one operation; no JavaScript runs from here.
 */
#ifndef G_OS_WIN32
static gboolean exec_wait_wake(gpointer data)
{
    *(bool *)data = true; /* the deadline, whatever the clock says to the loop */
    return G_SOURCE_REMOVE;
}
#endif

/* How long, in ms, a pipe has to empty once everything it can have is dead. */
#define EXEC_DRAIN 500

static bool exec_wait_until(GMainContext *where, bool *done, unsigned ms)
{
    gint64 deadline = ms ? g_get_monotonic_time() + (gint64)ms * 1000 : 0;

#ifndef G_OS_WIN32
    /*
     * **Elsewhere the context blocks until something happens.**  A sleep of a
     * millisecond per turn cost each event up to that millisecond, and a
     * child's run is several events (its output, its end, the pipes'
     * EOF): /bin/true took 5 ms, most of it asleep, and a program run once
     * per call -- a computer-algebra server -- paid that every time.  A
     * timeout source, attached before the first iteration, wakes the wait at
     * the deadline; the deadline is still checked on every turn.
     */
    GSource *wake = NULL;
    bool expired = false;
    if (deadline) {
        wake = g_timeout_source_new(ms);
        g_source_set_callback(wake, exec_wait_wake, &expired, NULL);
        g_source_attach(wake, where);
    }
    bool ok = true;
    while (!*done) {
        if (expired || (deadline && g_get_monotonic_time() >= deadline)) {
            ok = false;
            break;
        }
        g_main_context_iteration(where, TRUE);
    }
    if (wake) {
        g_source_destroy(wake);
        g_source_unref(wake);
    }
    return ok;
#else
    while (!*done) {
        if (deadline && g_get_monotonic_time() >= deadline)
            return false;
        g_main_context_iteration(where, FALSE);
        g_usleep(1000);
    }
    return true;
#endif
}

/*
 * Exec.Wait(argv, [options], [cancellable]) -- the child, run to the end, as
 * a record.
 *
 * The other spelling of the same call, for the case the asynchronous one makes
 * worse rather than better: a tool that runs a command it knows ends, looks at
 * what happened, and goes on.  `Translations.mergeAll` runs msgmerge over every
 * catalogue in turn, and with only a callback to work with that has to be
 * written as a recursion carrying its own index -- where this is a `for` loop
 * with nothing new in it.  Gambas spells it `EXEC ... WAIT`; .NET calls it
 * `WaitForExit`.  See docs/plans/async-plan.md for why the language stops here
 * rather than growing a word for *do this, then that*.
 *
 * **It freezes the window**, and that is the honest half of the bargain: nothing
 * paints and nothing responds until the child exits.  It is also what makes it
 * safe, unlike the DoEvents this resembles -- there is no nested main loop, so
 * no handler runs inside the wait and nothing can close the form the caller is
 * standing in.  A frozen window is visible; a live window that is lying is where
 * lifetime crashes come from.
 *
 * **A wait that never ends used to be the default, and that is not a default
 * a freeze can afford**: with no `Timeout` a command that never ends hung the
 * program with nothing chosen and nothing said.  It is half a minute now
 * (`BTA_WAIT_DEFAULT`, bta.h) -- well past the commands this is for -- and
 * `Timeout: 0` is the explicit *wait forever*.  For anything long, of unknown
 * length, or that has to show progress, the callback spelling is the one that
 * is right.
 *
 * Nothing here outlives the call: no job registered, no JSValue held across an
 * async boundary, nothing for bta_sys_cleanup() to free.  Which is the whole of
 * why it is short.
 */
static JSValue sys_exec_wait(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    /* `Wait(argv, [options], [cancellable])`: borrowed, argv holds it. */
    GCancellable *opt_cancel;

    if (!bta_cancellable_arg(ctx, &argc, argv, 1, "Exec.Wait", &opt_cancel))
        return JS_EXCEPTION;

    if (argc < 1 || !JS_IsArray(argv[0]))
        return JS_ThrowTypeError(ctx,
            "Exec.Wait(argv, [options]): argv must be an array");

    /* No callbacks to tell apart here, so the options are simply the second
     * argument -- and an array in that position is a mistake worth naming, since
     * it is what somebody reaching for a second command would write. */
    JSValueConst opts = JS_UNDEFINED;
    if (argc > 1 && JS_IsObject(argv[1]) && !JS_IsArray(argv[1])
        && !JS_IsFunction(ctx, argv[1])) {
        opts = argv[1];
    } else if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
        return JS_ThrowTypeError(ctx,
            "Exec.Wait(argv, [options]): the second argument is the options "
            "object -- Wait takes no callbacks, it answers with a record");
    }

    if (!bta_cancellable_not_option(ctx, opts, "Exec.Wait") ||
        !bta_options_refuse(ctx, opts, "Exec", "Wait"))
        return JS_EXCEPTION;

    GBytes *input = NULL;
    if (!exec_wait_input(ctx, opts, &input))
        return JS_EXCEPTION;

    GPtrArray *args = exec_build_argv(ctx, argv[0], "Exec.Wait");
    if (!args) {
        g_clear_pointer(&input, g_bytes_unref);
        return JS_EXCEPTION;
    }
    if (!exec_use_helper(ctx, opts, args, "Exec.Wait")) {
        g_ptr_array_unref(args);
        g_clear_pointer(&input, g_bytes_unref);
        return JS_EXCEPTION;
    }

    bool     split      = exec_wants_split(ctx, opts);
    unsigned timeout    = exec_millis(ctx, opts, "Timeout", BTA_WAIT_DEFAULT);
    unsigned kill_after = exec_millis(ctx, opts, "KillAfter", EXEC_KILL_AFTER);

    /*
     * A main context of this call's own, and it is what lets a blocking call
     * have a timeout at all.
     *
     * The sources GTK waits on live on the **default** context, and so do our
     * own `Timer`s and every pending asynchronous `Exec`.  Iterating a private
     * one runs the guard below and nothing else: no handler of the application's
     * can fire inside the wait, which is the whole difference between this and
     * DoEvents.  The window stays exactly as frozen as it was before there was a
     * timeout.
     *
     * **Pushed before the spawn**, which is load-bearing: GSubprocess takes the
     * thread-default context when it is constructed, and a child watch left on
     * the default context would never be dispatched by the loop below -- the
     * wait would hang with the child long finished.
     */
    GMainContext *priv = g_main_context_new();
    g_main_context_push_thread_default(priv);

    int pid_fd = -1;
    GSubprocessLauncher *launcher = exec_launcher(ctx, opts, split, &pid_fd);

    if (!launcher) {
        g_ptr_array_unref(args);
        g_clear_pointer(&input, g_bytes_unref);
        g_main_context_pop_thread_default(priv);
        g_main_context_unref(priv);
        return JS_EXCEPTION;       /* it threw on the way; that stands */
    }

    /*
     * **A token raised already starts nothing.** The cancel used to reach the
     * child only after the spawn, through `communicate`, and the kill that
     * followed raced the child's first instructions: `touch` with the token
     * raised still made its file 3 times in 200.  Asked here, after every
     * option has been read -- a getter among them can raise it -- and before
     * anything exists to be undone.
     */
    if ((opt_cancel && g_cancellable_is_cancelled(opt_cancel)) ||
        (bta_task_hard_cancellable(ctx) &&
         g_cancellable_is_cancelled(bta_task_hard_cancellable(ctx)))) {
        g_object_unref(launcher);
        g_ptr_array_unref(args);
        g_clear_pointer(&input, g_bytes_unref);
        g_main_context_pop_thread_default(priv);
        g_main_context_unref(priv);
        if (pid_fd >= 0)
            close(pid_fd);
        return JS_ThrowPlainError(ctx, "Exec.Wait failed: the operation was cancelled");
    }

    GError      *err  = NULL;
    GSubprocess *proc = g_subprocess_launcher_spawnv(
        launcher, (const gchar * const *)args->pdata, &err);
    g_object_unref(launcher);
    g_ptr_array_unref(args);

    if (!proc) {
        JSValue e = JS_ThrowPlainError(ctx, "Exec.Wait failed: %s",
                                       bta_gerror_text(err));
        g_clear_error(&err);
        g_clear_pointer(&input, g_bytes_unref);
        g_main_context_pop_thread_default(priv);
        g_main_context_unref(priv);
        if (pid_fd >= 0)
            close(pid_fd);
        return e;
    }

    /*
     * The pid the child wrote before `exec`, for the reason the callback
     * spelling explains: `GSubprocess` forgets the identifier as soon as its
     * worker reaps a leader that can have started a grandchild. This call
     * blocks anyway, so the bounded read costs nothing it did not already.
     */
#ifdef G_OS_WIN32
    const char *ident = g_subprocess_get_identifier(proc);
    pid_t       pid   = ident ? (pid_t)g_ascii_strtoll(ident, NULL, 10) : 0;
#else
    pid_t       pid   = exec_pid_from(pid_fd);

    if (pid <= 0) {
        const char *ident = g_subprocess_get_identifier(proc);

        pid = ident ? (pid_t)g_ascii_strtoll(ident, NULL, 10) : 0;
    }
#endif
#ifdef G_OS_WIN32
    /* The process group `Exec.Wait`'s timeout needs; NULL when this process is
     * already in a job that refuses nesting, and the old road still applies. */
    HANDLE win_job = exec_win_job_open(pid);
#endif

    /*
     * communicate writes nothing to stdin, drains both pipes and waits.
     * Draining is not optional: a child that fills a pipe nobody reads blocks
     * forever, which is the deadlock a hand-written wait-then-read walks into.
     * The async spelling of it, because a timeout needs a loop to fire on.
     */
    ExecWaitState w = { false, NULL, NULL, NULL };
    /*
     * An **empty** stdin and not none.
     *
     * The utf8 spelling takes a NULL there; the bytes one asserts on it when the
     * child has a stdin pipe -- which every child has had since `Write` was
     * added. Empty means the same thing it always meant: nothing is written, and
     * the pipe is closed, so a child that reads stdin sees the end of it rather
     * than waiting for a `Wait` that is already blocked on the child.
     */
    GBytes *stdin_bytes = input ? input : g_bytes_new_static("", 0);
    GCancellable *canc        = g_cancellable_new();
    /* A local signal linked to the caller's and to the task's *end now*: the
     * operation's own guard must not cancel either for the next call. */
    GCancellable *hard      = bta_task_hard_cancellable(ctx);
    gulong        opt_link  = bta_cancellable_link(opt_cancel, canc);
    gulong        hard_link = bta_cancellable_link(hard, canc);

    input = NULL;   /* the operation holds its own reference to it */
    g_subprocess_communicate_async(proc, stdin_bytes, canc,
                                   on_exec_wait_done, &w);
    g_bytes_unref(stdin_bytes);

    /*
     * The deadline is checked by this loop itself: on Windows a source
     * attached after the context had been iterated once was not woken by its
     * deadline, which is why the grace below never happened and a five-second
     * `KillAfter` waited for the child's own thirty seconds.  Elsewhere a
     * source attached before the wait wakes it (exec_wait_until).
     */
    bool late = !exec_wait_until(priv, &w.done, timeout);

    /* The two stages, the same ones the callback spelling arms on timers: asked
     * to end, then made to.  To the group, since the child leads one. */
    if (late) {
#ifdef G_OS_WIN32
        if (win_job)
            exec_win_job_kill(win_job);
        else
            exec_signal_group(proc, pid, false);
#else
        exec_signal_group(proc, pid, false);
#endif

        if (kill_after > 0)
            exec_wait_until(priv, &w.done, kill_after);

        if (!w.done) {
#ifdef G_OS_WIN32
            if (win_job)
                exec_win_job_kill(win_job);
            else
                exec_signal_group(proc, pid, true);
#else
            exec_signal_group(proc, pid, true);
#endif
        }
#ifdef G_OS_WIN32
        /* The job is the way to reach a grandchild; when it could not be
         * assigned, stopping the read is the last resort, and what was read
         * before it is all the caller gets. */
        if (!w.done) {
            g_cancellable_cancel(canc);
            exec_wait_until(priv, &w.done, 0);
        }
#else
        /* The group is dead, and a grandchild that left it (`setsid`, a daemon)
         * may hold the pipe for as long as it likes: 500 ms took 8 s. The read
         * gets a moment for what is on its way and is then given up, and with
         * it what was read. The child itself is reaped, for its status. */
        if (!w.done && !exec_wait_until(priv, &w.done, EXEC_DRAIN)) {
            g_cancellable_cancel(canc);
            exec_wait_until(priv, &w.done, 0);
            g_subprocess_wait(proc, NULL, NULL);
        }
#endif
    }

    /* A cancelled task has no `late` flag: the cancellable made communicate
     * return `G_IO_ERROR_CANCELLED`, and the child is still running.  It is
     * ours to end, or a stopped task leaves `sleep 10` behind.  The one
     * exception is the Windows guard above, which cancels its own read after
     * the deadline: that is a timeout, not a stop, and it has a `TimedOut`
     * answer of its own. */
    if (w.err && g_error_matches(w.err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        if (late) {
            g_clear_error(&w.err);
        } else {
#ifdef G_OS_WIN32
            if (win_job)
                exec_win_job_kill(win_job);
            else
                exec_signal_group(proc, pid, true);
#else
            exec_signal_group(proc, pid, true);
#endif
        }
    }

#ifdef G_OS_WIN32
    if (win_job)
        CloseHandle(win_job);
#endif

    if (opt_link)
        g_cancellable_disconnect(opt_cancel, opt_link);
    if (hard_link)
        g_cancellable_disconnect(hard, hard_link);
    g_object_unref(canc);

    g_main_context_pop_thread_default(priv);
    g_main_context_unref(priv);

    GBytes *out = w.out, *errs = w.errs;

    if (w.err) {
        JSValue e = JS_ThrowPlainError(ctx, "Exec.Wait failed: %s",
                                       bta_gerror_text(w.err));
        g_clear_error(&w.err);
        g_clear_pointer(&out, g_bytes_unref);
        g_clear_pointer(&errs, g_bytes_unref);
        g_object_unref(proc);
        return e;
    }

    /* -1 for a child stopped by a signal, as the callback spelling reports it:
     * it did not exit, so it has no status of its own, and the difference
     * between "failed" and "was stopped" is worth keeping.  A child the guard
     * ended is in exactly that state, which is why `TimedOut` is a separate
     * answer rather than a status nobody can tell apart. */
    int status = g_subprocess_get_if_exited(proc)
                     ? g_subprocess_get_exit_status(proc) : -1;

    /* On Windows stderr was piped even when the caller asked for it merged;
     * fold it into the answer here, in the order the pipes were drained.  On
     * POSIX a merged child has no `errs` and this is a no-op. */
    if (!split && errs) {
        GBytes *joined = exec_join_streams(out, errs);

        if (out)
            g_bytes_unref(out);
        g_bytes_unref(errs);
        out  = joined;
        errs = NULL;
    }

    JSValue result = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, result, "ExitCode", JS_NewInt32(ctx, status));
    JS_SetPropertyStr(ctx, result, "Output", exec_captured(ctx, out));
    JS_SetPropertyStr(ctx, result, "TimedOut", JS_NewBool(ctx, late));

    /*
     * `Errors` only when the two streams were asked for apart.  Merged, there is
     * no second stream to report and an empty string would read as *it wrote
     * nothing to stderr* -- which is a different claim.  The same reason the
     * callback spelling passes `undefined` rather than `"out"` for the origin of
     * a line when the streams are merged.
     */
    if (split)
        JS_SetPropertyStr(ctx, result, "Errors", exec_captured(ctx, errs));

    g_clear_pointer(&out, g_bytes_unref);
    g_clear_pointer(&errs, g_bytes_unref);
    g_object_unref(proc);
    return result;
}

/* ------------------------------------------------------------ Exec.Open */

/*
 * Exec.Open: a child spoken to one line at a time, and waited for.
 *
 * The third spelling, for the case the other two make slow or impossible: a
 * program that answers questions -- a computer-algebra server, a language
 * server, `bc` -- asked many times in a row by code that needs each answer
 * before it asks the next.  `Exec.Wait` per question starts a process per
 * question (some milliseconds each, and a solver asks hundreds); `Exec.Run`
 * keeps one alive but answers through callbacks on the main loop, which a
 * `Task` does not have.  This keeps one alive and answers in place, in the
 * window and in a task alike.
 *
 * **Each session has a main context of its own**, as `Exec.Wait` has for one
 * call: the reads and writes are asynchronous on it, and a call iterates it
 * until its line arrives, its deadline passes or its cancellable is raised --
 * so a wait can end, and no handler of the application's runs inside it.
 * The context is pushed as the thread's default around the spawn and around
 * each call, since GIO attaches what it starts to the thread-default one.
 *
 * **A call that does not end in time ends the child.** The protocol is a line
 * asked, a line answered; an answer that arrives after the caller gave up
 * would be read as the answer to the next question.  So a `Timeout`, a raised
 * `Cancellable` or a task's `Stop` kill the child (its whole group, as
 * `Exec.Wait`'s timeout does) and the session is over: `Running` false, and
 * the next call throws.  The caller opens another.
 *
 * stderr is not read: a protocol speaks on stdout, and a stream nobody reads
 * would fill and block the child.  It is silenced.
 */
typedef struct {
    GSubprocess      *proc;
    GMainContext     *priv;
    GOutputStream    *in;
    GDataInputStream *out;
    pid_t             pid;
#ifdef G_OS_WIN32
    HANDLE            win_job;
#endif
    unsigned          timeout;     /* a call's, unless it asks for its own */
    unsigned          kill_after;
    bool              ended;       /* killed, timed out, or its output ended */
    bool              timed_out;
    bool              input_closed;
    bool              exit_known;
    int               exit_code;   /* -1 for a child ended by a signal */
} ExecSession;

static JSClassID exec_session_class_id;

static bool session_wait_exit(ExecSession *s, unsigned ms);

/* The child and its group ended, now: a deadline passed, a token was raised,
 * or the session is going away with the child still in it. */
static void session_kill(ExecSession *s)
{
    if (!s->proc || s->exit_known)
        return;
#ifdef G_OS_WIN32
    if (s->win_job)
        exec_win_job_kill(s->win_job);
    else
        exec_signal_group(s->proc, s->pid, true);
#else
    exec_signal_group(s->proc, s->pid, true);
#endif
    s->ended = true;
}

typedef struct {
    bool    done;
    GError *err;
} SessionWait;

static void on_session_exit(GObject *src, GAsyncResult *res, gpointer data)
{
    SessionWait *w = data;

    g_subprocess_wait_finish(G_SUBPROCESS(src), res, &w->err);
    w->done = true;
}

/* Waits up to `ms` (0 for no deadline) for the child to be gone, and keeps
 * its status.  The caller has pushed the session's context. */
static bool session_wait_exit(ExecSession *s, unsigned ms)
{
    if (s->exit_known)
        return true;
    SessionWait w = { false, NULL };

    /* `w` is this frame's, so the operation ends before the frame does: left
     * on the context, it wrote its answer into a stack that was gone. */
    GCancellable *give_up = g_cancellable_new();

    g_subprocess_wait_async(s->proc, give_up, on_session_exit, &w);
    if (!exec_wait_until(s->priv, &w.done, ms)) {
        g_cancellable_cancel(give_up);
        exec_wait_until(s->priv, &w.done, 0);
    }
    g_object_unref(give_up);
    if (w.err) {
        g_clear_error(&w.err);
        return false;
    }
    s->exit_known = true;
    s->ended = true;
    s->exit_code = g_subprocess_get_if_exited(s->proc)
                 ? g_subprocess_get_exit_status(s->proc) : -1;
    return true;
}

static void session_finalizer(JSRuntime *rt, JSValue val)
{
    ExecSession *s = JS_GetOpaque(val, exec_session_class_id);

    (void)rt;
    if (!s)
        return;
    /* A session dropped with its child alive takes the child with it: a
     * server nobody can speak to any more is only a process to leak. */
    if (s->proc && !s->exit_known) {
        g_main_context_push_thread_default(s->priv);
        session_kill(s);
        session_wait_exit(s, 1000);
        g_main_context_pop_thread_default(s->priv);
    }
#ifdef G_OS_WIN32
    if (s->win_job)
        CloseHandle(s->win_job);
#endif
    g_clear_object(&s->out);
    g_clear_object(&s->in);
    g_clear_object(&s->proc);
    /* An operation still on the context (a wait the finalizer gave up on)
     * holds its own references; iterating once more lets it go. */
    while (g_main_context_iteration(s->priv, FALSE)) {}
    g_main_context_unref(s->priv);
    g_free(s);
}

static JSClassDef exec_session_class = {
    "Session",
    .finalizer = session_finalizer,
};

static ExecSession *session_of(JSContext *ctx, JSValueConst this_val, const char *who)
{
    ExecSession *s = JS_GetOpaque(this_val, exec_session_class_id);

    if (!s)
        JS_ThrowTypeError(ctx, "%s: not a session from Exec.Open", who);
    return s;
}

typedef struct {
    bool    done;
    char   *line;
    GError *err;
} SessionRead;

static void on_session_line(GObject *src, GAsyncResult *res, gpointer data)
{
    SessionRead *r = data;
    gsize        len = 0;

    r->line = g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(src), res, &len,
                                                   &r->err);
    r->done = true;
}

static void on_session_written(GObject *src, GAsyncResult *res, gpointer data)
{
    SessionWait *w = data;

    g_output_stream_write_all_finish(G_OUTPUT_STREAM(src), res, NULL, &w->err);
    w->done = true;
}

/* Milliseconds left before `deadline` (monotonic microseconds, 0 for none):
 * at least 1, so a deadline just passed still runs one turn. */
static unsigned session_left(gint64 deadline)
{
    if (!deadline)
        return 0;
    gint64 left = (deadline - g_get_monotonic_time()) / 1000;

    return left < 1 ? 1 : (unsigned)left;
}

/*
 * Waits for the operation `done` belongs to, up to `deadline` or until `mine` is
 * raised.  **What did not end is ended by its child's end, and that comes first**:
 * a read under way on a Windows pipe cannot be cancelled, so waiting for the
 * cancelled read and killing afterwards waited for the child, thirty seconds for a
 * `Timeout` of 300 ms.  The operation has finished when this returns, since what it
 * writes to is the caller's frame.  Answers false when it was cut short, with
 * `late` saying whether by the deadline or by the token.
 */
static bool session_await(ExecSession *s, bool *done, gint64 deadline,
                          GCancellable *mine, bool *late)
{
#ifdef G_OS_WIN32
    while (!*done && !g_cancellable_is_cancelled(mine) &&
           (!deadline || g_get_monotonic_time() < deadline)) {
        g_main_context_iteration(s->priv, FALSE);
        g_usleep(1000);
    }
#else
    /* The token ends the operation itself here, and wakes the context. */
    exec_wait_until(s->priv, done, session_left(deadline));
#endif
    if (*done)
        return true;
    *late = !g_cancellable_is_cancelled(mine);
    session_kill(s);
    g_cancellable_cancel(mine);
    exec_wait_until(s->priv, done, 0);
    return false;
}

/*
 * One exchange: `text` written (when not NULL; a newline added when it has
 * none), then a line read (when `read`), within `timeout` ms in all (0 for no
 * deadline) and until `cancel` is raised.  Answers the line as a string, or
 * `undefined` when nothing was to be read, or throws -- and a timeout or a
 * cancel ends the child first, since the answer it owes would otherwise be read
 * as the next one's.
 */
static JSValue session_exchange(JSContext *ctx, ExecSession *s, const char *who,
                                const char *text, bool read, unsigned timeout,
                                GCancellable *cancel)
{
    if (s->ended)
        return JS_ThrowPlainError(ctx, "%s: the program has ended%s", who,
                                  s->timed_out ? " (it did not answer in time)" : "");
    if (text && s->input_closed)
        return JS_ThrowPlainError(ctx, "%s: its input is closed", who);
    if (cancel && g_cancellable_is_cancelled(cancel))
        return JS_ThrowPlainError(ctx, "%s failed: the operation was cancelled", who);

    g_main_context_push_thread_default(s->priv);
    GCancellable *mine = g_cancellable_new();
    gulong        link = cancel ? bta_cancellable_link(cancel, mine) : 0;
    gint64        deadline = timeout ? g_get_monotonic_time() + (gint64)timeout * 1000 : 0;
    bool          late = false;
    bool          whole = true;      /* not cut short */
    GError       *err  = NULL;
    char         *line = NULL;
    char         *sent = NULL;

    if (text) {
        size_t n = strlen(text);

        sent = (n && text[n - 1] == '\n') ? g_strdup(text) : g_strconcat(text, "\n", NULL);
        SessionWait w = { false, NULL };

        g_output_stream_write_all_async(s->in, sent, strlen(sent), G_PRIORITY_DEFAULT,
                                        mine, on_session_written, &w);
        whole = session_await(s, &w.done, deadline, mine, &late);
        err   = w.err;
    }
    if (read && whole && !err) {
        SessionRead r = { false, NULL, NULL };

        g_data_input_stream_read_line_async(s->out, G_PRIORITY_DEFAULT, mine,
                                            on_session_line, &r);
        whole = session_await(s, &r.done, deadline, mine, &late);
        line  = r.line;
        err   = r.err;
    }
    bool cancelled = !late && (!whole ||
                               (err && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)));
    bool ended_out = read && !late && !cancelled && !err && !line;

    if (late || cancelled) {
        s->timed_out = late;
        session_kill(s);
        session_wait_exit(s, s->kill_after);
    } else if (ended_out || err) {
        /* its output ended (or a pipe broke): it is gone or going */
        s->ended = true;
        session_wait_exit(s, s->kill_after);
    }
    if (link)
        g_cancellable_disconnect(cancel, link);
    g_object_unref(mine);
    g_main_context_pop_thread_default(s->priv);
    g_free(sent);

    JSValue out;
    if (late) {
        out = JS_ThrowPlainError(ctx, "%s: no answer in %u ms; the program was ended",
                                 who, timeout);
    } else if (cancelled) {
        out = JS_ThrowPlainError(ctx, "%s failed: the operation was cancelled", who);
    } else if (ended_out) {
        if (s->exit_known && s->exit_code >= 0)
            out = JS_ThrowPlainError(ctx, "%s: the program ended without an answer (exit %d)",
                                     who, s->exit_code);
        else
            out = JS_ThrowPlainError(ctx, "%s: the program ended without an answer", who);
    } else if (err) {
        out = JS_ThrowPlainError(ctx, "%s failed: %s", who, bta_gerror_text(err));
    } else if (read) {
        /* a line ends at \n; a Windows child's \r goes with it */
        size_t n = strlen(line);

        if (n && line[n - 1] == '\r')
            line[n - 1] = '\0';
        out = JS_NewString(ctx, line);
    } else {
        out = JS_UNDEFINED;
    }
    g_clear_error(&err);
    g_free(line);
    return out;
}

/* A call's own `Timeout`, from `{ Timeout }` in the options slot, or the
 * session's. */
static bool session_timeout(JSContext *ctx, ExecSession *s, int argc, JSValueConst *argv,
                            int at, const char *member, unsigned *out)
{
    *out = s->timeout;
    if (argc <= at || JS_IsUndefined(argv[at]) || JS_IsNull(argv[at]))
        return true;
    if (!JS_IsObject(argv[at]) || JS_IsArray(argv[at]) || JS_IsFunction(ctx, argv[at])) {
        JS_ThrowTypeError(ctx, "Session.%s: the options are an object, { Timeout }", member);
        return false;
    }
    if (!bta_options_refuse(ctx, argv[at], "Session", member))
        return false;
    *out = exec_millis(ctx, argv[at], "Timeout", s->timeout);
    return !JS_HasException(ctx);
}

static JSValue session_ask_in(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv, GCancellable *cancel)
{
    ExecSession *s = session_of(ctx, this_val, "Session.Ask");
    unsigned     timeout;

    if (!s)
        return JS_EXCEPTION;
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "Session.Ask(text, [options]): text is a string");
    if (!session_timeout(ctx, s, argc, argv, 1, "Ask", &timeout))
        return JS_EXCEPTION;
    const char *text = JS_ToCString(ctx, argv[0]);

    if (!text)
        return JS_EXCEPTION;
    JSValue r = session_exchange(ctx, s, "Session.Ask", text, true, timeout, cancel);

    JS_FreeCString(ctx, text);
    return r;
}
BTA_CANCEL_SCOPED(session_ask, "Session.Ask")

static JSValue session_read_in(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv, GCancellable *cancel)
{
    ExecSession *s = session_of(ctx, this_val, "Session.ReadLine");
    unsigned     timeout;

    if (!s)
        return JS_EXCEPTION;
    if (!session_timeout(ctx, s, argc, argv, 0, "ReadLine", &timeout))
        return JS_EXCEPTION;
    return session_exchange(ctx, s, "Session.ReadLine", NULL, true, timeout, cancel);
}
BTA_CANCEL_SCOPED(session_read, "Session.ReadLine")

static JSValue session_write_in(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv, GCancellable *cancel)
{
    ExecSession *s = session_of(ctx, this_val, "Session.Write");

    if (!s)
        return JS_EXCEPTION;
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "Session.Write(text): text is a string");
    const char *text = JS_ToCString(ctx, argv[0]);

    if (!text)
        return JS_EXCEPTION;
    JSValue r = session_exchange(ctx, s, "Session.Write", text, false, s->timeout, cancel);

    JS_FreeCString(ctx, text);
    if (JS_IsException(r))
        return r;
    return JS_DupValue(ctx, this_val);
}
BTA_CANCEL_SCOPED(session_write, "Session.Write")

static JSValue session_close_input(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv)
{
    ExecSession *s = session_of(ctx, this_val, "Session.CloseInput");

    (void)argc; (void)argv;
    if (!s)
        return JS_EXCEPTION;
    if (s->input_closed || s->ended)
        return JS_FALSE;
    g_output_stream_close(s->in, NULL, NULL);
    s->input_closed = true;
    return JS_TRUE;
}

static JSValue session_close(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv)
{
    ExecSession *s = session_of(ctx, this_val, "Session.Close");

    (void)argc; (void)argv;
    if (!s)
        return JS_EXCEPTION;
    if (!s->input_closed && !s->ended) {
        g_output_stream_close(s->in, NULL, NULL);
        s->input_closed = true;
    }
    g_main_context_push_thread_default(s->priv);
    if (!session_wait_exit(s, s->kill_after)) {
        session_kill(s);
        session_wait_exit(s, s->kill_after);
    }
    g_main_context_pop_thread_default(s->priv);
    s->ended = true;
    return s->exit_known ? JS_NewInt32(ctx, s->exit_code) : JS_NULL;
}

static JSValue session_kill_js(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv)
{
    ExecSession *s = session_of(ctx, this_val, "Session.Kill");

    (void)argc; (void)argv;
    if (!s)
        return JS_EXCEPTION;
    if (s->exit_known)
        return JS_FALSE;
    g_main_context_push_thread_default(s->priv);
    session_kill(s);
    session_wait_exit(s, s->kill_after);
    g_main_context_pop_thread_default(s->priv);
    return JS_TRUE;
}

static JSValue session_get_running(JSContext *ctx, JSValueConst this_val)
{
    ExecSession *s = session_of(ctx, this_val, "Session.Running");

    if (!s)
        return JS_EXCEPTION;
    if (!s->ended && !s->exit_known) {
        /* gone by itself since the last call: ask without waiting */
        g_main_context_push_thread_default(s->priv);
        while (g_main_context_iteration(s->priv, FALSE)) {}
        g_main_context_pop_thread_default(s->priv);
    }
    return JS_NewBool(ctx, !s->ended && !s->exit_known &&
                           g_subprocess_get_identifier(s->proc) != NULL);
}

static JSValue session_get_exit(JSContext *ctx, JSValueConst this_val)
{
    ExecSession *s = session_of(ctx, this_val, "Session.ExitCode");

    if (!s)
        return JS_EXCEPTION;
    return s->exit_known ? JS_NewInt32(ctx, s->exit_code) : JS_NULL;
}

static JSValue session_get_pid(JSContext *ctx, JSValueConst this_val)
{
    ExecSession *s = session_of(ctx, this_val, "Session.ProcessId");

    if (!s)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, (int32_t)s->pid);
}

static JSValue session_get_timed_out(JSContext *ctx, JSValueConst this_val)
{
    ExecSession *s = session_of(ctx, this_val, "Session.TimedOut");

    if (!s)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, s->timed_out);
}

/* type Session */
static const JSCFunctionListEntry exec_session_funcs[] = {
    /* Ask(text, [options], [cancellable]) -> string
     *   writes `text` as a line (a newline added when it has none) and waits
     *   for the line the program answers, which it returns without its
     *   newline. Within the session's `Timeout` or the call's own; one not met,
     *   a raised `Cancellable` or a task's `Stop` **end the program**, since
     *   its late answer would be read as the next question's, and throw. A
     *   program whose output ends without an answer throws with its exit code
     *   @options Timeout
     */
    JS_CFUNC_DEF("Ask", 3, session_ask),
    /* Write(text, [cancellable]) -> Session
     *   writes `text` as a line and reads nothing: for a program that is told
     *   things before it is asked. Answers the session
     */
    JS_CFUNC_DEF("Write", 2, session_write),
    /* ReadLine([options], [cancellable]) -> string
     *   waits for the next line the program prints, as `Ask` does after its
     *   question: for a greeting, or a second line of one answer
     *   @options Timeout
     */
    JS_CFUNC_DEF("ReadLine", 2, session_read),
    /* CloseInput() -> bool
     *   the end of the program's input, which tells one that reads until it
     *   ends to finish; answers whether there was still an input to close
     */
    JS_CFUNC_DEF("CloseInput", 0, session_close_input),
    /* Close() -> number
     *   closes the program's input and waits for it to end -- `KillAfter` ms,
     *   then ends it -- and answers its exit code (`-1` for one ended by a
     *   signal). The way to finish a session; one that is dropped ends its
     *   program when it is collected
     */
    JS_CFUNC_DEF("Close", 0, session_close),
    /* Kill() -> bool
     *   ends the program and its group now; answers whether it was still
     *   running
     */
    JS_CFUNC_DEF("Kill", 0, session_kill_js),
    /* Running
     *   whether the program is still there to be asked
     */
    JS_CGETSET_DEF("Running", session_get_running, NULL),
    /* ExitCode
     *   its exit code once it has ended, `-1` for a signal; `null` before
     */
    JS_CGETSET_DEF("ExitCode", session_get_exit, NULL),
    /* ProcessId
     *   the program's process id (on Windows, `bintana-exec.exe`'s, the head
     *   of its group)
     */
    JS_CGETSET_DEF("ProcessId", session_get_pid, NULL),
    /* TimedOut
     *   whether a call's deadline is what ended it
     */
    JS_CGETSET_DEF("TimedOut", session_get_timed_out, NULL),
};

static JSValue sys_exec_open(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 1 || !JS_IsArray(argv[0]))
        return JS_ThrowTypeError(ctx, "Exec.Open(argv, [options]): argv must be an array");

    JSValueConst opts = JS_UNDEFINED;
    if (argc > 1 && JS_IsObject(argv[1]) && !JS_IsArray(argv[1]) &&
        !JS_IsFunction(ctx, argv[1])) {
        opts = argv[1];
    } else if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
        return JS_ThrowTypeError(ctx,
            "Exec.Open(argv, [options]): the second argument is the options object");
    }
    if (!bta_cancellable_not_option(ctx, opts, "Exec.Open") ||
        !bta_options_refuse(ctx, opts, "Exec", "Open"))
        return JS_EXCEPTION;

    GPtrArray *args = exec_build_argv(ctx, argv[0], "Exec.Open");
    if (!args)
        return JS_EXCEPTION;
    if (!exec_use_helper(ctx, opts, args, "Exec.Open")) {
        g_ptr_array_unref(args);
        return JS_EXCEPTION;
    }
    unsigned timeout    = exec_millis(ctx, opts, "Timeout", BTA_WAIT_DEFAULT);
    unsigned kill_after = exec_millis(ctx, opts, "KillAfter", EXEC_KILL_AFTER);

    /* Pushed before the spawn, as Exec.Wait's: GSubprocess takes the
     * thread-default context when it is made, and its child watch with it. */
    GMainContext *priv = g_main_context_new();
    g_main_context_push_thread_default(priv);

    int pid_fd = -1;
    GSubprocessLauncher *launcher = exec_launcher(ctx, opts, true, &pid_fd);

    if (!launcher) {
        g_ptr_array_unref(args);
        g_main_context_pop_thread_default(priv);
        g_main_context_unref(priv);
        return JS_EXCEPTION;
    }
    /* stdin and stdout are the protocol; stderr, read by nobody, would fill
     * and block the child */
    GSubprocessFlags flags = G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                             G_SUBPROCESS_FLAGS_STDERR_SILENCE;
#if !defined(G_OS_WIN32) && GLIB_CHECK_VERSION(2, 72, 0)
    flags |= G_SUBPROCESS_FLAGS_SEARCH_PATH_FROM_ENVP;
#endif
    g_subprocess_launcher_set_flags(launcher, flags);

    if (bta_task_hard_cancellable(ctx) &&
        g_cancellable_is_cancelled(bta_task_hard_cancellable(ctx))) {
        g_object_unref(launcher);
        g_ptr_array_unref(args);
        g_main_context_pop_thread_default(priv);
        g_main_context_unref(priv);
        if (pid_fd >= 0)
            close(pid_fd);
        return JS_ThrowPlainError(ctx, "Exec.Open failed: the operation was cancelled");
    }

    GError      *err  = NULL;
    GSubprocess *proc = g_subprocess_launcher_spawnv(
        launcher, (const gchar * const *)args->pdata, &err);
    g_object_unref(launcher);
    g_ptr_array_unref(args);
    if (!proc) {
        JSValue e = JS_ThrowPlainError(ctx, "Exec.Open failed: %s", bta_gerror_text(err));

        g_clear_error(&err);
        g_main_context_pop_thread_default(priv);
        g_main_context_unref(priv);
        if (pid_fd >= 0)
            close(pid_fd);
        return e;
    }

    ExecSession *s = g_new0(ExecSession, 1);
    s->proc       = proc;
    s->priv       = priv;
    s->timeout    = timeout;
    s->kill_after = kill_after;
    s->exit_code  = -1;
#ifdef G_OS_WIN32
    const char *ident = g_subprocess_get_identifier(proc);
    s->pid     = ident ? (pid_t)g_ascii_strtoll(ident, NULL, 10) : 0;
    s->win_job = exec_win_job_open(s->pid);
#else
    s->pid = exec_pid_from(pid_fd);
    if (s->pid <= 0) {
        const char *ident = g_subprocess_get_identifier(proc);

        s->pid = ident ? (pid_t)g_ascii_strtoll(ident, NULL, 10) : 0;
    }
#endif
    s->in  = g_object_ref(g_subprocess_get_stdin_pipe(proc));
    s->out = g_data_input_stream_new(g_subprocess_get_stdout_pipe(proc));
    g_data_input_stream_set_newline_type(s->out, G_DATA_STREAM_NEWLINE_TYPE_LF);
    g_main_context_pop_thread_default(priv);

    JSValue obj = JS_NewObjectClass(ctx, exec_session_class_id);
    if (JS_IsException(obj)) {
        /* no object to own it: the session goes the way the finalizer takes it */
        g_main_context_push_thread_default(s->priv);
        session_kill(s);
        session_wait_exit(s, 1000);
        g_main_context_pop_thread_default(s->priv);
        g_clear_object(&s->out);
        g_clear_object(&s->in);
        g_clear_object(&s->proc);
        g_main_context_unref(s->priv);
        g_free(s);
        return obj;
    }
    JS_SetOpaque(obj, s);
    return obj;
}

/* The session class, once per runtime (a task's runtime has its own). */
static void exec_session_install(JSContext *ctx)
{
    JSRuntime *rt = JS_GetRuntime(ctx);

    JS_NewClassID(rt, &exec_session_class_id);
    if (!JS_IsRegisteredClass(rt, exec_session_class_id))
        JS_NewClass(rt, exec_session_class_id, &exec_session_class);
    JSValue proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, proto, exec_session_funcs,
                               G_N_ELEMENTS(exec_session_funcs));
    JS_SetClassProto(ctx, exec_session_class_id, proto);
}


/* ---------------------------------------------------------------- timers */

typedef struct {
    JSContext *ctx;
    JSValue    fn;
    guint      id;
    bool       repeat;
} TimerJob;

static GHashTable *timers;   /* guint id -> TimerJob*, owned by the GSource */

static void timer_destroy(gpointer data)
{
    TimerJob *t = data;

    if (timers)
        g_hash_table_remove(timers, GUINT_TO_POINTER(t->id));
    JS_FreeValue(t->ctx, t->fn);
    g_free(t);
}

static gboolean on_timer(gpointer data)
{
    TimerJob *t = data;

    JSValue r = JS_Call(t->ctx, t->fn, JS_UNDEFINED, 0, NULL);
    if (JS_IsException(r))
        bta_dump_error(t->ctx);
    JS_FreeValue(t->ctx, r);
    bta_drain_jobs(JS_GetRuntime(t->ctx));

    return t->repeat ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

static JSValue sys_set_timer(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, int magic)
{
    if (argc < 1 || !JS_IsFunction(ctx, argv[0]))
        return JS_ThrowTypeError(ctx, "a function is required");

    /*
     * A delay that is not a number is refused rather than read as 0: ToInt32
     * made `"500ms"`, `NaN` and a `Timer.After(fn, 300)` with its arguments the
     * wrong way round all fire at once -- and an `Every` at 0 runs on every
     * turn of the loop, a core at 100 % with nothing said. Past what a `guint`
     * of milliseconds holds (Infinity included) is clamped to that, about
     * forty-nine days, which is what "never" means to a timer; ToInt32 used to
     * wrap 3e9 negative and then clamp *that* to 0.
     */
    double d = 0;
    if (argc > 1 && !bta_to_number(ctx, argv[1], "Timer delay", &d))
        return JS_EXCEPTION;
    guint ms = d <= 0 ? 0 : d >= (double)G_MAXUINT ? G_MAXUINT : (guint)d;

    TimerJob *t = g_new0(TimerJob, 1);
    t->ctx    = ctx;
    t->fn     = JS_DupValue(ctx, argv[0]);
    t->repeat = magic != 0;

    /* The GSource owns the job; timer_destroy releases the callback whether it
     * ends by itself, by clearTimeout, or at teardown. */
    t->id = g_timeout_add_full(G_PRIORITY_DEFAULT, ms, on_timer, t, timer_destroy);

    if (!timers)
        timers = g_hash_table_new(NULL, NULL);
    g_hash_table_insert(timers, GUINT_TO_POINTER(t->id), t);

    return JS_NewInt32(ctx, (int32_t)t->id);
}

static JSValue sys_clear_timer(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    int32_t id;
    if (argc < 1)
        return JS_UNDEFINED;
    if (JS_ToInt32(ctx, &id, argv[0]))
        return JS_EXCEPTION;              /* the conversion threw: it stands */

    if (timers && g_hash_table_contains(timers, GUINT_TO_POINTER(id)))
        g_source_remove((guint)id);   /* fires timer_destroy */
    return JS_UNDEFINED;
}

/* ----------------------------------------------------------- Environment */

/*
 * The context a program was started in: its environment, its directory, and the
 * few facts about the machine that a program acts on rather than displays.
 *
 * One object and not a member here and a member there, because they are one
 * subject and they are asked together: a runner reads `DISPLAY`, decides on
 * `HasDisplay`, names a scratch directory after `ProcessId` and builds with
 * `ProcessorCount`.  Those were four different shell builtins and are one class.
 *
 * What is deliberately *not* here: the command line, which is `Application.Arguments`
 * because it belongs to the application and not to the system, and quitting,
 * which is `Application.Quit` for the same reason.
 */
/* `g_getenv` and `g_setenv` are not safe against each other; a worker reads
 * while the main thread can still write, so the two share this lock. */
static GMutex env_lock;

static JSValue env_get(JSContext *ctx, JSValueConst this_val,
                       int argc, JSValueConst *argv)
{
    const char *name = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    JSValue     out;

    if (!name)
        return JS_ThrowTypeError(ctx, "Environment.Get(name) expects a name");

    g_mutex_lock(&env_lock);
    const char *value = g_getenv(name);
    out = value ? JS_NewString(ctx, value) : JS_NULL;
    g_mutex_unlock(&env_lock);

    JS_FreeCString(ctx, name);
    return out;
}

/*
 * Set for this process *and everything it starts afterwards*, which is what
 * `export` means in the shell and the only reason to change one's own.
 *
 * `null` removes.  A single child's environment is `Exec`'s `Env`, and that is
 * the one to reach for first: it says what it changes and for whom, where this
 * changes it for everything started from here on.
 */
static JSValue env_set(JSContext *ctx, JSValueConst this_val,
                       int argc, JSValueConst *argv)
{
    const char *name = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    const char *value = NULL;
    bool        remove;

    if (!name)
        return JS_ThrowTypeError(ctx, "Environment.Set(name, value) expects a name");

    /* Converted before the lock: `JS_ToCString` may run a `toString`. */
    remove = argc < 2 || JS_IsNull(argv[1]) || JS_IsUndefined(argv[1]);
    if (!remove) {
        value = JS_ToCString(ctx, argv[1]);
        if (!value) {
            JS_FreeCString(ctx, name);
            return JS_EXCEPTION;
        }
    }

    g_mutex_lock(&env_lock);
    if (remove)
        g_unsetenv(name);
    else
        g_setenv(name, value, TRUE);
    g_mutex_unlock(&env_lock);

    if (value)
        JS_FreeCString(ctx, value);
    JS_FreeCString(ctx, name);
    return JS_UNDEFINED;
}

/* Every name at once, as an ordinary object: what a program reports when it says
 * where it ran, and a fresh copy each time because `Set` moves underneath it. */
static JSValue env_variables(JSContext *ctx, JSValueConst this_val)
{
    JSValue out = JS_NewObject(ctx);

    g_mutex_lock(&env_lock);
    char **all = g_get_environ();
    for (int i = 0; all && all[i]; i++) {
        char *eq = strchr(all[i], '=');
        if (!eq)
            continue;
        *eq = '\0';
        JS_SetPropertyStr(ctx, out, all[i], JS_NewString(ctx, eq + 1));
    }
    g_strfreev(all);
    g_mutex_unlock(&env_lock);
    return out;
}

static JSValue env_cwd_get(JSContext *ctx, JSValueConst this_val)
{
    char   *cwd = g_get_current_dir();
    JSValue v   = JS_NewString(ctx, cwd);
    g_free(cwd);
    return v;
}

static JSValue env_cwd_set(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    const char *path = bta_file_path(ctx, val, "Environment.CurrentDirectory");
    if (!path)
        return JS_EXCEPTION;

    /* Refused rather than ignored: a relative path resolved against a directory
     * that was never entered is the kind of wrong that shows up three calls
     * later, in whatever tried to read a file. */
    int rc = g_chdir(path);
    if (rc != 0) {
        JSValue e = bta_throw_text(ctx, "cannot enter %s: %s",
                                   path, bta_errno_text(errno));
        JS_FreeCString(ctx, path);
        return e;
    }
    JS_FreeCString(ctx, path);
    return JS_UNDEFINED;
}

/*
 * Whether this environment offers a display -- and *not* whether this process
 * has opened one.
 *
 * That is the question a program asks before starting something that needs a
 * screen, which is the only reason to ask it: a console project has no display
 * of its own by construction, yet the child it is about to run may have a
 * perfectly good one.  The two variables are the two ways a Linux desktop says
 * so, and a runner that finds neither is the runner that reaches for Xvfb.
 */
static JSValue env_has_display(JSContext *ctx, JSValueConst this_val)
{
#if defined(G_OS_WIN32)
    /* A Windows session has a display and no variable says so: the two the
     * Linux desktop publishes are about *which* one, and a runner asking this
     * question must not go looking for Xvfb. */
    return JS_TRUE;
#elif defined(__APPLE__)
    /* Quartz has a display and sets neither DISPLAY nor WAYLAND_DISPLAY. */
    return JS_TRUE;
#else
    g_mutex_lock(&env_lock);
    const char *x11     = g_getenv("DISPLAY");
    const char *wayland = g_getenv("WAYLAND_DISPLAY");
    bool        has     = (x11 && *x11) || (wayland && *wayland);

    g_mutex_unlock(&env_lock);
    return JS_NewBool(ctx, has);
#endif
}

/*
 * Enumerable, unlike the defaults these macros carry, and it is not decoration:
 * `Object.keys(Environment)` is what the IDE's completion asks -- a table of
 * *names* and not of members, so a global that gains one in C gains it there
 * with nothing changed.  A member nobody can enumerate is a member the IDE
 * cannot offer.
 */
static const JSCFunctionListEntry env_props[] = {
    /* Get(name) -> string
     *   the variable, or `null` — which is the difference between *empty* and
     *   *not set*, and both happen
     */
    JS_CFUNC_DEF2("Get", 1, env_get, JS_PROP_C_W_E),
    /* Set(name, value)
     *   sets one; `null` **removes** it. It is `export`, so it affects
     *   everything started **afterwards** and nothing already running
     */
    JS_CFUNC_DEF2("Set", 2, env_set, JS_PROP_C_W_E),
    /* Variables -> { }
     *   all of them at once, as an object
     */
    JS_CGETSET_DEF2("Variables", env_variables, NULL,
                    JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE),
    /* CurrentDirectory -> string
     *   where the process is. **Assigning enters it, and throws if there is
     *   no such directory** — a failure worth hearing about, since everything
     *   relative afterwards would otherwise be wrong
     */
    JS_CGETSET_DEF2("CurrentDirectory", env_cwd_get, env_cwd_set,
                    JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE),
    /* HasDisplay -> boolean
     *   whether there is a screen at all — what a tool that may run over ssh
     *   asks before opening a window. It asks the environment (`DISPLAY`,
     *   `WAYLAND_DISPLAY`), not this process
     */
    JS_CGETSET_DEF2("HasDisplay", env_has_display, NULL,
                    JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE),
};

/* ---------------------------------------------------------------- Screen
 *
 * How big the desktop is, and how many pieces it is in.
 *
 * A program that wants to open a window the height of the screen, adapt to a
 * laptop panel, or put a palette on the second monitor had nothing to ask:
 * `Form.Bounds()` answers for the window and `Application` for the desktop's
 * decorations, and neither knows what it is sitting on.
 *
 * **The numbers are in the same pixels a form's `Width` is** -- logical ones,
 * with the scale factor answered separately -- so `Screen.Width / 2` is a window
 * width and not a surprise on a HiDPI panel.
 */

/* The monitors this display has, or NULL where there is no display: a console
 * project (`main`) never opened one, and everything below answers nothing rather
 * than refusing -- "how big is the screen" has an honest answer of zero when
 * there is no screen, and a program asking is usually deciding a default. */
static GListModel *screen_monitors(void)
{
    GdkDisplay *display = gdk_display_get_default();

    return display ? gdk_display_get_monitors(display) : NULL;
}

/*
 * The monitor a `Screen.Width` means.
 *
 * **GTK4 has no primary monitor** -- `gdk_screen_get_primary_monitor` went with
 * GTK3, because Wayland does not answer it -- so the one that matters is the one
 * the user is looking at, which is the one the application's active window is
 * on. With no window yet (`Form_Open`, before anything is shown) it is the first
 * the display lists, which is the only other answer there is.
 */
static GdkMonitor *screen_current(void)
{
    GdkDisplay *display = gdk_display_get_default();
    if (!display)
        return NULL;

    BtaApp *app = bta_current_app();
    GtkWindow *win = app && app->gapp ? gtk_application_get_active_window(app->gapp) : NULL;

    if (win && gtk_widget_get_realized(GTK_WIDGET(win))) {
        GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(win));
        GdkMonitor *at      = surface ? gdk_display_get_monitor_at_surface(display, surface)
                                      : NULL;
        if (at)
            return at;
    }

    GListModel *monitors = gdk_display_get_monitors(display);
    if (!monitors || g_list_model_get_n_items(monitors) == 0)
        return NULL;

    /* The list owns it and `get_item` hands over a reference; the display keeps
     * the monitor alive either way, so it goes straight back. */
    GdkMonitor *first = g_list_model_get_item(monitors, 0);
    if (first)
        g_object_unref(first);
    return first;
}

enum { SCREEN_WIDTH, SCREEN_HEIGHT, SCREEN_SCALE };

static JSValue screen_geometry(JSContext *ctx, JSValueConst this_val, int magic)
{
    GdkMonitor *m = screen_current();
    if (!m)
        return JS_NewInt32(ctx, magic == SCREEN_SCALE ? 1 : 0);

    if (magic == SCREEN_SCALE)
        return JS_NewInt32(ctx, gdk_monitor_get_scale_factor(m));

    GdkRectangle r;
    gdk_monitor_get_geometry(m, &r);
    return JS_NewInt32(ctx, magic == SCREEN_WIDTH ? r.width : r.height);
}

/*
 * Every monitor, in the display's own order, each `{ X, Y, Width, Height,
 * Scale, Name }`.
 *
 * `X`/`Y` are where this monitor sits in the desktop's coordinates, which is
 * what makes two of them addressable at all: a window on the second screen is
 * one placed past the first one's width. `Name` is the connector (`HDMI-1`,
 * `eDP-1`) -- a key to remember a choice by, not prose to show.
 */
static JSValue screen_list(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    JSValue     out      = JS_NewArray(ctx);
    GListModel *monitors = screen_monitors();
    guint       n        = monitors ? g_list_model_get_n_items(monitors) : 0;

    for (guint i = 0; i < n; i++) {
        GdkMonitor *m = g_list_model_get_item(monitors, i);
        if (!m)
            continue;

        GdkRectangle r;
        gdk_monitor_get_geometry(m, &r);

        const char *name = gdk_monitor_get_connector(m);
        JSValue     one  = JS_NewObject(ctx);

        JS_SetPropertyStr(ctx, one, "X",      JS_NewInt32(ctx, r.x));
        JS_SetPropertyStr(ctx, one, "Y",      JS_NewInt32(ctx, r.y));
        JS_SetPropertyStr(ctx, one, "Width",  JS_NewInt32(ctx, r.width));
        JS_SetPropertyStr(ctx, one, "Height", JS_NewInt32(ctx, r.height));
        JS_SetPropertyStr(ctx, one, "Scale",
                          JS_NewInt32(ctx, gdk_monitor_get_scale_factor(m)));
        JS_SetPropertyStr(ctx, one, "Name",   JS_NewString(ctx, name ? name : ""));

        JS_SetPropertyUint32(ctx, out, i, one);
        g_object_unref(m);
    }
    return out;
}

static JSValue screen_get_width(JSContext *ctx, JSValueConst t)
{ return screen_geometry(ctx, t, SCREEN_WIDTH); }
static JSValue screen_get_height(JSContext *ctx, JSValueConst t)
{ return screen_geometry(ctx, t, SCREEN_HEIGHT); }
static JSValue screen_get_scale(JSContext *ctx, JSValueConst t)
{ return screen_geometry(ctx, t, SCREEN_SCALE); }

static JSValue screen_get_touch(JSContext *ctx, JSValueConst t)
{
    GdkDisplay *display = gdk_display_get_default();
    GdkSeat    *seat    = display ? gdk_display_get_default_seat(display) : NULL;

    return JS_NewBool(ctx, seat &&
                      (gdk_seat_get_capabilities(seat) & GDK_SEAT_CAPABILITY_TOUCH));
}

#ifndef BTA_HEADLESS
static const JSCFunctionListEntry screen_props[] = {
    /* Width
     *   the width of the monitor the application's **active window** is on —
     *   the first one the display lists before any window is shown, and `0`
     *   with no display at all
     */
    JS_CGETSET_DEF("Width",  screen_get_width,  NULL),
    /* Height
     *   its height, likewise
     */
    JS_CGETSET_DEF("Height", screen_get_height, NULL),
    /* Scale
     *   that monitor's scale factor, `1` unless the panel is HiDPI
     */
    JS_CGETSET_DEF("Scale",  screen_get_scale,  NULL),
    /* Touch
     *   whether the display has a touch screen at all (the seat reports one),
     *   which is not whether the person is using it: a laptop with one is `true`
     *   under a mouse. It is for choosing bigger targets, never for hiding the
     *   mouse's way
     */
    JS_CGETSET_DEF("Touch",  screen_get_touch,  NULL),
    /* Monitors() -> { X, Y, Width, Height, Scale, Name }[]
     *   every monitor: `X`/`Y` are where it sits in the desktop's
     *   coordinates, `Width`/`Height`/`Scale` are its own, and `Name` is the
     *   connector — `"HDMI-1"`, `"eDP-1"` — **a key to remember a choice by,
     *   not prose to show**
     */
    JS_CFUNC_DEF("Monitors", 0, screen_list),
};
#endif

/* ------------------------------------------------------------- Clipboard */

/*
 * Copying is immediate; pasting is not, and cannot be: the clipboard belongs to
 * whoever owns the selection, and its contents arrive when that application
 * answers.  So Copy is a call and Paste takes a callback, like Dialog -- the
 * asymmetry is the platform's, not a choice.
 */
typedef struct {
    JSContext    *ctx;
    JSValue       cb;
    GCancellable *cancel;   /* cancelled at teardown, so the read answers */
} PasteJob;

static GList *paste_jobs;   /* PasteJob*, reads in flight */

static void paste_job_free(PasteJob *job)
{
    paste_jobs = g_list_remove(paste_jobs, job);
    JS_FreeValue(job->ctx, job->cb);
    g_clear_object(&job->cancel);
    g_free(job);
}

static GdkClipboard *clipboard_of(void)
{
    GdkDisplay *display = gdk_display_get_default();
    return display ? gdk_display_get_clipboard(display) : NULL;
}

static JSValue sys_clip_copy(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    const char *text = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!text)
        return JS_ThrowTypeError(ctx, "Clipboard.Copy(text) expects a string");

    GdkClipboard *clip = clipboard_of();
#ifdef G_OS_WIN32
    /*
     * **An empty string is not offered as text on Windows: the clipboard is
     * emptied instead.** GDK 4.24.1 promises `CF_UNICODETEXT` and renders it
     * when another process asks; zero bytes written leave its stream's buffer
     * NULL, and closing the stream converts that NULL --
     * `g_utf8_to_utf16: assertion 'str != NULL' failed`, then an access
     * violation in libgtk. Measured: `Copy("")` and one `Get-Clipboard` from
     * PowerShell, two crashes in two; `Copy("palabra")`, none. `Paste` answers
     * `""` for an empty clipboard, so a Bintana reader sees the same thing.
     *
     * Releasing GDK's content alone is not emptying: the system clipboard kept
     * what the previous owner had put there, and a later `Paste` answered that
     * old text. So the clipboard is emptied as well -- `OpenClipboard(NULL)`
     * leaves it with no owner -- retried briefly, because GDK's own clipboard
     * thread may hold it open at that moment. GDK hears the change through its
     * format listener.
     */
    if (clip && !*text) {
        gdk_clipboard_set_content(clip, NULL);
        for (int i = 0; i < 20; i++) {
            if (OpenClipboard(NULL)) {
                EmptyClipboard();
                CloseClipboard();
                break;
            }
            Sleep(5);
        }
    } else
#endif
    if (clip)
        gdk_clipboard_set_text(clip, text);

    JS_FreeCString(ctx, text);
    return JS_UNDEFINED;
}

static void on_paste(GObject *src, GAsyncResult *res, gpointer user_data)
{
    PasteJob *job  = user_data;
    GError   *err  = NULL;
    char     *text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(src), res, &err);

    g_clear_error(&err);   /* nothing to paste is an empty string, not an error */

    /*
     * **Teardown cancels the read and drops the job**, with its context, so
     * there is no JS left to call. Asked by membership -- the pointer is only
     * compared, never read -- because the job may be gone by the time the
     * cancelled read answers. This branch used to claim the same thing while
     * passing a NULL cancellable, so it could not happen.
     */
    if (!g_list_find(paste_jobs, job)) {
        g_free(text);
        return;
    }

    /* Nothing to paste is an empty string, not an error: a clipboard holding an
     * image is as ordinary as an empty one. */
    JSValue arg = JS_NewString(job->ctx, text ? text : "");
    JSValue r   = JS_Call(job->ctx, job->cb, JS_UNDEFINED, 1, &arg);

    if (JS_IsException(r))
        bta_dump_error(job->ctx);
    JS_FreeValue(job->ctx, r);
    JS_FreeValue(job->ctx, arg);
    bta_drain_jobs(JS_GetRuntime(job->ctx));

    g_free(text);
    paste_job_free(job);
}

static JSValue sys_clip_paste(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    if (argc < 1 || !JS_IsFunction(ctx, argv[0]))
        return JS_ThrowTypeError(ctx,
            "Clipboard.Paste(callback) needs a callback: reading is asynchronous");

    GdkClipboard *clip = clipboard_of();
    if (!clip)
        return JS_ThrowPlainError(ctx, "no display, no clipboard");

    PasteJob *job = g_new0(PasteJob, 1);
    job->ctx    = ctx;
    job->cb     = JS_DupValue(ctx, argv[0]);
    job->cancel = g_cancellable_new();
    paste_jobs  = g_list_prepend(paste_jobs, job);

    gdk_clipboard_read_text_async(clip, job->cancel, on_paste, job);
    return JS_UNDEFINED;
}

/* --------------------------------------------------- the clipboard, images */

/*
 * An image is `Bytes` and not a control: the same currency `Http` answers with
 * and `Picture.LoadBytes` takes, and exactly what `QrView.ToPng()` and
 * `DrawingArea.ToPng()` hand over. GDK sniffs the format, so an application
 * never names one -- a PNG, a JPEG, anything a loader knows, and the same road
 * the picture controls already take (`bta_texture_from_bytes`).
 */
static JSValue sys_clip_copy_image(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    GdkTexture *texture = bta_texture_from_bytes(ctx,
                                argc > 0 ? argv[0] : JS_UNDEFINED,
                                "Clipboard.CopyImage");
    if (!texture)
        return JS_EXCEPTION;

    GdkClipboard *clip = clipboard_of();
    if (clip)
        gdk_clipboard_set_texture(clip, texture);

    g_object_unref(texture);
    return JS_UNDEFINED;
}

static void on_paste_image(GObject *src, GAsyncResult *res, gpointer user_data)
{
    PasteJob *job  = user_data;
    GError   *err  = NULL;
    GdkTexture *texture = gdk_clipboard_read_texture_finish(GDK_CLIPBOARD(src), res, &err);

    g_clear_error(&err);   /* nothing to paste is null, not an error */

    /* The same membership question `on_paste` asks and for the same reason:
     * teardown frees the job with the read still armed, and the context goes
     * with it. Nothing of the job's is touched on that road. */
    if (!g_list_find(paste_jobs, job)) {
        g_clear_object(&texture);
        return;
    }

    /* A clipboard holding text answers null: asking for an image where there
     * is none is as ordinary as an empty clipboard. */
    JSValue arg = JS_NULL;
    if (texture) {
        GBytes *png = gdk_texture_save_to_png_bytes(texture);

        if (png) {
            size_t      len  = 0;
            const void *data = g_bytes_get_data(png, &len);

            arg = bta_bytes_new(job->ctx, data, len);
            g_bytes_unref(png);
        }
        g_object_unref(texture);
    }

    JSValue r = JS_Call(job->ctx, job->cb, JS_UNDEFINED, 1, &arg);
    if (JS_IsException(r))
        bta_dump_error(job->ctx);
    JS_FreeValue(job->ctx, r);
    JS_FreeValue(job->ctx, arg);
    bta_drain_jobs(JS_GetRuntime(job->ctx));

    paste_job_free(job);
}

static JSValue sys_clip_paste_image(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    if (argc < 1 || !JS_IsFunction(ctx, argv[0]))
        return JS_ThrowTypeError(ctx,
            "Clipboard.PasteImage(callback) needs a callback: reading is asynchronous");

    GdkClipboard *clip = clipboard_of();
    if (!clip)
        return JS_ThrowPlainError(ctx, "no display, no clipboard");

    PasteJob *job = g_new0(PasteJob, 1);
    job->ctx    = ctx;
    job->cb     = JS_DupValue(ctx, argv[0]);
    job->cancel = g_cancellable_new();
    paste_jobs  = g_list_prepend(paste_jobs, job);

    gdk_clipboard_read_texture_async(clip, job->cancel, on_paste_image, job);
    return JS_UNDEFINED;
}

/* ---------------------------------------------------------------- Dialog */

/*
 * GTK4 file dialogs are asynchronous, so these take a callback rather than
 * returning a path.  The callback is a strong reference held from C; it is
 * released on every path out, including the user cancelling.
 */
typedef struct {
    JSContext    *ctx;
    JSValue       cb;
    GCancellable *cancel;   /* cancelled at teardown, so the dialog answers */
} DialogJob;

enum { DLG_FOLDER, DLG_FILE, DLG_SAVE, DLG_FILES };

#define DIALOG_MODE_KEY "bta-dialog-mode"


static GList *dialog_jobs;

static void dialog_job_free(DialogJob *job)
{
    dialog_jobs = g_list_remove(dialog_jobs, job);
    JS_FreeValue(job->ctx, job->cb);
    g_clear_object(&job->cancel);
    g_free(job);
}

static void dialog_job_finish(DialogJob *job, char *path)
{
    if (path && JS_IsFunction(job->ctx, job->cb)) {
        JSValue arg = JS_NewString(job->ctx, path);
        JSValue r   = JS_Call(job->ctx, job->cb, JS_UNDEFINED, 1, &arg);
        if (JS_IsException(r))
            bta_dump_error(job->ctx);
        JS_FreeValue(job->ctx, r);
        JS_FreeValue(job->ctx, arg);
        bta_drain_jobs(JS_GetRuntime(job->ctx));
    }
    g_free(path);
    dialog_job_free(job);
}

/*
 * Several files, which GTK answers as a list: the callback is handed an array
 * of paths, in the order the chooser gives them, and only when there is at
 * least one -- cancelling answers nothing, as every dialog here does. A file
 * with no local path (one a portal only lends as a URI) is left out rather
 * than handed over as something `File` cannot open.
 */
static void on_dialog_many_done(GObject *src, GAsyncResult *res, gpointer user_data)
{
    DialogJob  *job   = user_data;
    GError     *err   = NULL;
    GListModel *files = gtk_file_dialog_open_multiple_finish(GTK_FILE_DIALOG(src),
                                                             res, &err);
    g_clear_error(&err);

    if (!g_list_find(dialog_jobs, job)) {      /* torn down meanwhile */
        g_clear_object(&files);
        return;
    }

    JSContext *ctx   = job->ctx;
    JSValue    paths = JS_NewArray(ctx);
    uint32_t   n     = 0;

    for (guint i = 0; files && i < g_list_model_get_n_items(files); i++) {
        GFile *f    = g_list_model_get_item(files, i);
        char  *path = g_file_get_path(f);

        if (path)
            JS_SetPropertyUint32(ctx, paths, n++, JS_NewString(ctx, path));
        g_free(path);
        g_object_unref(f);
    }
    g_clear_object(&files);

    if (n && JS_IsFunction(ctx, job->cb)) {
        JSValue r = JS_Call(ctx, job->cb, JS_UNDEFINED, 1, (JSValueConst *)&paths);
        if (JS_IsException(r))
            bta_dump_error(ctx);
        JS_FreeValue(ctx, r);
        bta_drain_jobs(JS_GetRuntime(ctx));
    }
    JS_FreeValue(ctx, paths);
    dialog_job_free(job);
}

static void on_dialog_done(GObject *src, GAsyncResult *res, gpointer user_data)
{
    DialogJob    *job    = user_data;
    GtkFileDialog *dlg   = GTK_FILE_DIALOG(src);
    GError       *err    = NULL;
    GFile        *file;

    /* Which finish() applies is recorded by the caller in the dialog's data. */
    switch (GPOINTER_TO_INT(g_object_get_data(src, DIALOG_MODE_KEY))) {
    case DLG_FOLDER:
        file = gtk_file_dialog_select_folder_finish(dlg, res, &err);
        break;
    case DLG_SAVE:
        file = gtk_file_dialog_save_finish(dlg, res, &err);
        break;
    default:
        file = gtk_file_dialog_open_finish(dlg, res, &err);
        break;
    }

    char *path = file ? g_file_get_path(file) : NULL;
    g_clear_object(&file);
    g_clear_error(&err);   /* cancelling is not an error worth raising */

    /* Teardown cancelled the dialog and dropped the job, context and all: the
     * pointer is only compared, never read. */
    if (!g_list_find(dialog_jobs, job)) {
        g_free(path);
        return;
    }
    dialog_job_finish(job, path);
}

/*
 * One `Filters` entry: a [label, patterns] pair.
 *
 *     Filters: [["Images", "*.png *.jpg *.svg"], ["All files", "*"]]
 *
 * A list of pairs and not `{ "Images": "*.png" }` for a reason that is not
 * taste: the label is prose, and prose in code is translated by the caller
 * (`Locale.Text("Images")`) exactly as a dialog title is.  A literal heading a
 * `Locale.Text` call is what the IDE's extractor collects; an object key would
 * have been invisible to it, so the convenient spelling is the one that quietly
 * cannot be translated.
 *
 * Patterns are space separated, and `*.ext` becomes a **suffix** rather than a
 * glob.  GTK's pattern matching is case sensitive, so `*.png` would not match
 * `PHOTO.PNG` -- which is not what anyone writing `*.png` means.  Anything else
 * is added as the glob it looks like.
 */
static bool dialog_add_filter(JSContext *ctx, GListStore *store,
                              JSValueConst filters, uint32_t i)
{
    JSValue pair = JS_GetPropertyUint32(ctx, filters, i);
    JSValue lv   = JS_UNDEFINED, pv = JS_UNDEFINED;

    if (JS_IsArray(pair)) {
        lv = JS_GetPropertyUint32(ctx, pair, 0);
        pv = JS_GetPropertyUint32(ctx, pair, 1);
    }
    if (!JS_IsString(lv) || !JS_IsString(pv)) {
        JS_FreeValue(ctx, lv);
        JS_FreeValue(ctx, pv);
        JS_FreeValue(ctx, pair);
        JS_ThrowTypeError(ctx,
            "Filters[%u] must be a [label, patterns] pair of strings, "
            "as [\"Images\", \"*.png *.jpg\"]", i);
        return false;
    }

    const char *label = JS_ToCString(ctx, lv);
    const char *pats  = JS_ToCString(ctx, pv);
    GtkFileFilter *f  = gtk_file_filter_new();
    int            n  = 0;

    gtk_file_filter_set_name(f, label);

    char **words = g_strsplit_set(pats ? pats : "", " \t\n", -1);
    for (int k = 0; words[k]; k++) {
        const char *p = words[k];
        if (!*p)
            continue;                              /* two spaces in a row */
        if (g_str_has_prefix(p, "*.") && !strpbrk(p + 2, "*?[]"))
            gtk_file_filter_add_suffix(f, p + 2);
        else
            gtk_file_filter_add_pattern(f, p);
        n++;
    }
    g_strfreev(words);

    JS_FreeCString(ctx, label);
    JS_FreeCString(ctx, pats);
    JS_FreeValue(ctx, lv);
    JS_FreeValue(ctx, pv);
    JS_FreeValue(ctx, pair);

    /* A filter with no pattern matches nothing, so it hides every file in the
     * chooser and looks like an empty directory.  Refused rather than shown. */
    if (n == 0) {
        g_object_unref(f);
        JS_ThrowTypeError(ctx, "Filters[%u] has no patterns", i);
        return false;
    }
    g_list_store_append(store, f);
    g_object_unref(f);
    return true;
}

static bool dialog_set_filters(JSContext *ctx, GtkFileDialog *dlg,
                               JSValueConst filters)
{
    if (!JS_IsArray(filters)) {
        JS_ThrowTypeError(ctx, "Filters must be a list of [label, patterns] pairs");
        return false;
    }

    JSValue  lenv = JS_GetPropertyStr(ctx, filters, "length");
    uint32_t n    = 0;
    JS_ToUint32(ctx, &n, lenv);
    JS_FreeValue(ctx, lenv);

    /* An empty list is not a complaint: it means the same as no `Filters` at
     * all, which is the rule `sources` in a project.btp already follows. */
    if (n == 0)
        return true;

    GListStore *store = g_list_store_new(GTK_TYPE_FILE_FILTER);
    for (uint32_t i = 0; i < n; i++) {
        if (!dialog_add_filter(ctx, store, filters, i)) {
            g_object_unref(store);
            return false;
        }
    }

    gtk_file_dialog_set_filters(dlg, G_LIST_MODEL(store));

    /* The first one is what the dialog opens on: a list whose head is not the
     * filter you meant is a list in the wrong order. */
    GtkFileFilter *first = g_list_model_get_item(G_LIST_MODEL(store), 0);
    gtk_file_dialog_set_default_filter(dlg, first);
    g_object_unref(first);

    g_object_unref(store);       /* the dialog holds its own reference */
    return true;
}

/*
 * The optional options object, spelled the way `SourceEditor.Search`'s is:
 *
 *     { Folder, Name, Filters }
 *
 * `Folder` is where the chooser opens and `Name` the name it starts on -- the
 * one a save dialog puts in its field, and the file an open dialog preselects.
 */
static bool dialog_apply_options(JSContext *ctx, GtkFileDialog *dlg,
                                 JSValueConst opts)
{
    if (JS_IsUndefined(opts) || JS_IsNull(opts))
        return true;

    if (!JS_IsObject(opts)) {
        JS_ThrowTypeError(ctx, "the options are an object: { Folder, Name, Filters }");
        return false;
    }

    JSValue v = JS_GetPropertyStr(ctx, opts, "Folder");
    if (JS_IsString(v)) {
        const char *s = JS_ToCString(ctx, v);
        GFile      *f = g_file_new_for_path(s);
        gtk_file_dialog_set_initial_folder(dlg, f);
        g_object_unref(f);
        JS_FreeCString(ctx, s);
    }
    JS_FreeValue(ctx, v);

    v = JS_GetPropertyStr(ctx, opts, "Name");
    if (JS_IsString(v)) {
        const char *s = JS_ToCString(ctx, v);
        gtk_file_dialog_set_initial_name(dlg, s);
        JS_FreeCString(ctx, s);
    }
    JS_FreeValue(ctx, v);

    v = JS_GetPropertyStr(ctx, opts, "Filters");
    bool ok = JS_IsUndefined(v) || dialog_set_filters(ctx, dlg, v);
    JS_FreeValue(ctx, v);
    return ok;
}

static JSValue sys_dialog(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv, int magic)
{
    const char *title = argc > 0 && JS_IsString(argv[0])
                            ? JS_ToCString(ctx, argv[0]) : NULL;

    /*
     * (title, cb) or (title, options, cb).  Which one is decided by type
     * rather than by counting: the callback is the argument that is a function,
     * so the options stay optional without an overload per shape.
     */
    int          i    = 1;
    JSValueConst opts = JS_UNDEFINED;
    if (argc > i && !JS_IsFunction(ctx, argv[i]))
        opts = argv[i++];
    JSValueConst cb = argc > i ? argv[i] : JS_UNDEFINED;

    if (!JS_IsFunction(ctx, cb)) {
        JS_FreeCString(ctx, title);
        return JS_ThrowTypeError(ctx, "a callback is required: the dialog is async");
    }
    static const char *const DIALOG_NAMES[] = {
        "OpenFolder", "OpenFile", "SaveFile", "OpenFiles"
    };
    if (!bta_options_refuse(ctx, opts, "Dialog", DIALOG_NAMES[magic])) {
        JS_FreeCString(ctx, title);
        return JS_EXCEPTION;
    }

    GtkFileDialog *dlg = gtk_file_dialog_new();
    if (title)
        gtk_file_dialog_set_title(dlg, title);
    JS_FreeCString(ctx, title);

    /* Refused options throw with the offending value, as every setter in this
     * runtime does -- before anything asynchronous is under way to be left
     * half started. */
    if (!dialog_apply_options(ctx, dlg, opts)) {
        g_object_unref(dlg);
        return JS_EXCEPTION;
    }

    DialogJob *job = g_new0(DialogJob, 1);
    job->ctx    = ctx;
    job->cb     = JS_DupValue(ctx, cb);
    job->cancel = g_cancellable_new();
    dialog_jobs = g_list_prepend(dialog_jobs, job);

    BtaApp    *app    = bta_current_app();
    GtkWindow *parent = app && app->gapp
                            ? gtk_application_get_active_window(app->gapp) : NULL;

    g_object_set_data(G_OBJECT(dlg), DIALOG_MODE_KEY, GINT_TO_POINTER(magic));

    switch (magic) {
    case DLG_FOLDER:
        gtk_file_dialog_select_folder(dlg, parent, job->cancel, on_dialog_done, job);
        break;
    case DLG_SAVE:
        gtk_file_dialog_save(dlg, parent, job->cancel, on_dialog_done, job);
        break;
    case DLG_FILES:
        gtk_file_dialog_open_multiple(dlg, parent, job->cancel, on_dialog_many_done, job);
        break;
    default:
        gtk_file_dialog_open(dlg, parent, job->cancel, on_dialog_done, job);
        break;
    }
    g_object_unref(dlg);
    return JS_UNDEFINED;
}

/*
 * `(title, [options], cb)` for the colour and font choosers, the shape every
 * dialog here has: the callback is the argument that is a function, and what
 * the chooser opens on is `{ Current }`. Until 2026-12-01 it was the second
 * argument itself (`Dialog.Color(title, "#204060", cb)`), the one dialog shape
 * of its own; a text there is refused by name rather than read. `*current` is
 * a C string to free with `JS_FreeCString`, or NULL. Answers false with an
 * exception pending.
 */
static bool chooser_args(JSContext *ctx, int argc, JSValueConst *argv,
                         const char *verb, JSValueConst *cb,
                         const char **current)
{
    *current = NULL;
    int          i    = 1;
    JSValueConst opts = JS_UNDEFINED;
    if (argc > i && !JS_IsFunction(ctx, argv[i]))
        opts = argv[i++];
    *cb = argc > i ? argv[i] : JS_UNDEFINED;

    if (JS_IsString(opts)) {
        JS_ThrowTypeError(ctx, "%s(title, [options], callback): what it opens on is "
                               "{ Current }, not a second argument", verb);
        return false;
    }
    if (!JS_IsFunction(ctx, *cb)) {
        JS_ThrowTypeError(ctx, "%s(title, [options], callback) needs a callback: it is async",
                          verb);
        return false;
    }
    if (JS_IsUndefined(opts))
        return true;
    if (!JS_IsObject(opts)) {
        JS_ThrowTypeError(ctx, "%s: options is an object, { Current }", verb);
        return false;
    }

    JSPropertyEnum *props = NULL;
    uint32_t        n     = 0;
    if (JS_GetOwnPropertyNames(ctx, &props, &n, opts, JS_GPN_STRING_MASK) < 0)
        return false;
    bool bad = false;
    for (uint32_t k = 0; k < n && !bad; k++) {
        const char *key = JS_AtomToCString(ctx, props[k].atom);
        bad = !key || strcmp(key, "Current") != 0;
        if (bad && key)
            JS_ThrowTypeError(ctx, "%s: no option called '%s'; the one there is is Current",
                              verb, key);
        JS_FreeCString(ctx, key);
    }
    JS_FreePropertyEnum(ctx, props, n);
    if (bad)
        return false;

    JSValue v = JS_GetPropertyStr(ctx, opts, "Current");
    if (JS_IsException(v))
        return false;
    if (!JS_IsUndefined(v) && !JS_IsNull(v) && !JS_IsString(v)) {
        JS_FreeValue(ctx, v);
        JS_ThrowTypeError(ctx, "%s: Current is text", verb);
        return false;
    }
    if (JS_IsString(v))
        *current = JS_ToCString(ctx, v);
    JS_FreeValue(ctx, v);
    return true;
}

/*
 * Dialog.Color(title, [options], cb) -- the desktop's colour chooser.
 *
 * This one cannot be a Bintana form the way AskForm and the icon chooser are:
 * a colour wheel is not something the widget set can be talked into being. So
 * it is a primitive, and the same asynchronous bargain as the file dialogs --
 * GTK4 has no modal answer to give.
 *
 * What comes back is a CSS colour string, which is exactly what Background and
 * Foreground take: the chooser hands over what the property was going to be
 * assigned anyway. Cancelling calls nothing, which is how "never mind" stays
 * different from "no colour".
 */
static void on_color_done(GObject *src, GAsyncResult *res, gpointer user_data)
{
    DialogJob      *job = user_data;
    GtkColorDialog *dlg = GTK_COLOR_DIALOG(src);
    GError         *err = NULL;

    GdkRGBA *rgba = gtk_color_dialog_choose_rgba_finish(dlg, res, &err);
    char    *css  = rgba ? gdk_rgba_to_string(rgba) : NULL;

    if (rgba)
        gdk_rgba_free(rgba);
    g_clear_error(&err);          /* cancelling is not an error worth raising */

    /* Same as the file dialog's: teardown may have taken the job away. */
    if (!g_list_find(dialog_jobs, job)) {
        g_free(css);
        return;
    }

    /* The same finish as a file dialog's: a heap string handed to the callback
     * and freed, or nothing at all. */
    dialog_job_finish(job, css);
}

static JSValue sys_color_dialog(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    JSValueConst cb;
    const char  *current;
    if (!chooser_args(ctx, argc, argv, "Dialog.Color", &cb, &current))
        return JS_EXCEPTION;
    const char *title = argc > 0 && JS_IsString(argv[0])
                            ? JS_ToCString(ctx, argv[0]) : NULL;

    GtkColorDialog *dlg = gtk_color_dialog_new();
    if (title)
        gtk_color_dialog_set_title(dlg, title);

    /* Where the wheel opens. A colour that does not parse is not an error: it
     * simply means there is nothing to start from. */
    GdkRGBA  start;
    GdkRGBA *from = NULL;
    if (current && *current && gdk_rgba_parse(&start, current))
        from = &start;

    JS_FreeCString(ctx, title);
    JS_FreeCString(ctx, current);

    DialogJob *job = g_new0(DialogJob, 1);
    job->ctx    = ctx;
    job->cb     = JS_DupValue(ctx, cb);
    job->cancel = g_cancellable_new();
    dialog_jobs = g_list_prepend(dialog_jobs, job);

    BtaApp    *app    = bta_current_app();
    GtkWindow *parent = app && app->gapp
                            ? gtk_application_get_active_window(app->gapp) : NULL;

    gtk_color_dialog_choose_rgba(dlg, parent, from, job->cancel, on_color_done, job);
    g_object_unref(dlg);
    return JS_UNDEFINED;
}

/*
 * Dialog.Font(title, [options], cb) -- the desktop's font chooser.
 *
 * The same road as Dialog.Color: a font list is not a Bintana form, GTK4 has
 * no modal answer to give, and the callback is the answer. What comes back is
 * a Pango description, which is exactly what `Widget.Font` takes -- so the
 * chooser hands over what the property was going to be assigned anyway.
 * Cancelling calls nothing, which is how "never mind" stays different from
 * "the theme's own font".
 */
static void on_font_done(GObject *src, GAsyncResult *res, gpointer user_data)
{
    DialogJob     *job = user_data;
    GtkFontDialog *dlg = GTK_FONT_DIALOG(src);
    GError        *err = NULL;

    PangoFontDescription *desc =
        gtk_font_dialog_choose_font_finish(dlg, res, &err);
    char *text = desc ? pango_font_description_to_string(desc) : NULL;

    if (desc)
        pango_font_description_free(desc);
    g_clear_error(&err);          /* cancelling is not an error worth raising */

    /* Same as the colour chooser's: teardown may have taken the job away. */
    if (!g_list_find(dialog_jobs, job)) {
        g_free(text);
        return;
    }

    dialog_job_finish(job, text);
}

static JSValue sys_font_dialog(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    JSValueConst cb;
    const char  *current;
    if (!chooser_args(ctx, argc, argv, "Dialog.Font", &cb, &current))
        return JS_EXCEPTION;
    const char *title = argc > 0 && JS_IsString(argv[0])
                            ? JS_ToCString(ctx, argv[0]) : NULL;

    GtkFontDialog *dlg = gtk_font_dialog_new();
    if (title)
        gtk_font_dialog_set_title(dlg, title);

    /* Where it opens. Pango takes almost anything -- "," comes back as
     * "Normal" -- so a description that is not a font simply starts the
     * chooser from what it spells; judging it here is Widget.Font's rule. */
    PangoFontDescription *from = NULL;
    if (current && *current)
        from = pango_font_description_from_string(current);

    JS_FreeCString(ctx, title);
    JS_FreeCString(ctx, current);

    DialogJob *job = g_new0(DialogJob, 1);
    job->ctx    = ctx;
    job->cb     = JS_DupValue(ctx, cb);
    job->cancel = g_cancellable_new();
    dialog_jobs = g_list_prepend(dialog_jobs, job);

    BtaApp    *app    = bta_current_app();
    GtkWindow *parent = app && app->gapp
                            ? gtk_application_get_active_window(app->gapp) : NULL;

    gtk_font_dialog_choose_font(dlg, parent, from, job->cancel, on_font_done, job);
    if (from)
        pango_font_description_free(from);
    g_object_unref(dlg);
    return JS_UNDEFINED;
}

/*
 * monotonic() -- milliseconds on a clock that only ever goes forward.
 *
 * **The one thing `Date` cannot do.**  A `Date` is the wall clock, and a wall
 * clock is a *setting*: NTP steps it, a timezone change moves it, somebody fixes
 * it by hand.  Any of those during a measurement makes the answer wrong, and a
 * step backwards makes it **negative** -- which is how a stopwatch built on
 * `Date.now()` reports a lap that took minus four seconds.
 *
 * `g_get_monotonic_time()` is the clock the GLib main loop already schedules
 * every `Timer` against, so this is not a second notion of time in the runtime:
 * it is the one that was already there, published.  It counts from an
 * unspecified point -- the machine's boot, on Linux -- so a single reading means
 * nothing and only the **difference between two** does.  Which is exactly why
 * the name a project sees is `Stopwatch` and not this one: a bare number nobody
 * can interpret invites being printed, stored, or compared against a date.
 * rad.js captures it and `close_hatches` takes the name away, on the same terms
 * as `setTimeout` and for the same reason.
 *
 * Microseconds underneath, handed out as milliseconds with the fraction kept:
 * `Timer` speaks milliseconds, so a duration measured here is in the same unit
 * as the delay that was asked for, and something timing a loop still gets the
 * places it needs.
 */
static JSValue js_monotonic(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    return JS_NewFloat64(ctx, g_get_monotonic_time() / 1000.0);
}

/*
 * `File.LoadBytes(path)` and `File.SaveBytes(path, bytes)`.
 *
 * The pair `Load`/`Save` could not be: they are UTF-8 text, so a PNG read
 * through them comes back with its bytes replaced and written back out
 * destroyed. These are the same two operations with nothing in the way, and the
 * value they carry is a `Bytes`.
 *
 * They are separate calls rather than a flag on the existing pair because the
 * *return type* is what differs, and a function whose answer is a string or an
 * object depending on an argument is the shape every caller gets wrong once.
 */
static JSValue sys_file_load_bytes_in(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv, GCancellable *cancel)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "File.LoadBytes(path) needs a path");

    const char *path = bta_file_path(ctx, argv[0], "File.LoadBytes");
    if (!path)
        return JS_EXCEPTION;

    char   *data = NULL;
    gsize   len  = 0;
    GError *err  = NULL;
    GFile  *file = g_file_new_for_path(path);

    if (!g_file_load_contents(file, cancel,
                              &data, &len, NULL, &err)) {
        JSValue e = bta_throw_text(ctx, "cannot read %s: %s", path,
                                   bta_gerror_text(err));
        g_clear_error(&err);
        g_object_unref(file);
        JS_FreeCString(ctx, path);
        return e;
    }
    g_object_unref(file);

    JSValue out = bta_bytes_new(ctx, data, len);
    g_free(data);
    JS_FreeCString(ctx, path);
    return out;
}
BTA_CANCEL_SCOPED(sys_file_load_bytes, "File.LoadBytes")

static JSValue sys_file_save_bytes(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "File.SaveBytes(path, bytes) needs a path");

    const char *path = bta_file_path(ctx, argv[0], "File.SaveBytes");
    if (!path)
        return JS_EXCEPTION;

    size_t         len   = 0;
    const uint8_t *bytes = argc > 1 ? bta_bytes_get(argv[1], &len) : NULL;

    if (!bytes) {
        JS_FreeCString(ctx, path);
        return JS_ThrowTypeError(ctx, "File.SaveBytes(path, bytes) needs a Bytes "
                                      "-- File.Save is the one that takes text");
    }

    GError *err = NULL;
    bool    ok  = file_write(path, (const char *)bytes, len, &err);

    if (!ok) {
        JSValue e = bta_throw_text(ctx, "cannot write %s: %s", path,
                                   bta_gerror_text(err));
        g_clear_error(&err);
        JS_FreeCString(ctx, path);
        return e;
    }
    JS_FreeCString(ctx, path);
    return JS_UNDEFINED;
}

/* ------------------------------------------------------------------ Hash
 *
 * A checksum, which is the one thing a program cannot talk itself out of
 * needing: a file compared against a published digest, a cache key off a value
 * in memory, a password checked against what was stored.
 *
 * Before this the answer was `Exec.Run(["sha256sum", path])` and parsing the first
 * field -- a child process, a tool that has to be installed, and an output
 * format the program does not own -- and for a value that was never on disk
 * there was no answer at all.
 *
 * **The implementation is GLib's** (`GChecksum`), already linked, so what is
 * written here is the surface and the refusals: which algorithms, hex out, and a
 * file read in chunks rather than loaded whole.
 */

static const struct { const char *name; GChecksumType type; } HASHES[] = {
    { "Md5",    G_CHECKSUM_MD5 },
    { "Sha1",   G_CHECKSUM_SHA1 },
    { "Sha256", G_CHECKSUM_SHA256 },
    { "Sha512", G_CHECKSUM_SHA512 },
};

enum { HASH_MD5, HASH_SHA1, HASH_SHA256, HASH_SHA512 };   /* HASHES' own order */

/*
 * A string's digest -- or a `Bytes`'s, which is the case this exists for.
 *
 * **What is hashed is the text's UTF-8 bytes** -- what every other tool means
 * by the hash of a string, so a digest computed here matches `sha256sum` over
 * the same text in a file. A `Bytes` is hashed as the bytes it is, which is the
 * case a checksum is for and the one that had no answer at all until there was
 * a value to carry a file in. A value that is not text has to
 * become text first (`JSON.stringify`, a `Decimal`'s own digits), and that is
 * the caller's decision because the encoding is part of what was hashed.
 */
static const uint8_t *hmac_input(JSContext *ctx, JSValueConst v, const char *who,
                                 const char *what, size_t *len, const char **text);

static JSValue sys_hash_text(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, int magic)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Hash.%s(text) needs the text", HASHES[magic].name);

    /* A `Bytes` is hashed as the bytes it is -- which is the case a checksum
     * is *for*, and the one that had no answer at all before there was a value
     * to carry a file in. Text is still text, hashed as its UTF-8. */
    char           who[32];
    size_t         len   = 0;
    const char    *text  = NULL;

    g_snprintf(who, sizeof who, "Hash.%s", HASHES[magic].name);

    const uint8_t *bytes = hmac_input(ctx, argv[0], who, "value", &len, &text);

    if (!bytes)
        return JS_EXCEPTION;

    char *hex = g_compute_checksum_for_data(HASHES[magic].type,
                                            (const guchar *)bytes, len);
    JSValue out = JS_NewString(ctx, hex ? hex : "");

    g_free(hex);
    if (text)
        JS_FreeCString(ctx, text);
    return out;
}

static JSValue sys_hash_hmac(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv);
static JSValue sys_hash_verify(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv);

/*
 * Written out rather than built in a loop over `HASHES`, and that is not
 * repetition for its own sake: `tests/api.sh` reads these tables out of the C to
 * hold `llm/library.md` to being complete, and a member whose name is only ever
 * a variable is a member the check cannot see. A surface nobody can enumerate is
 * a surface nobody has to document.
 */
static const JSCFunctionListEntry hash_props[] = {
    /* Md5(v) -> string
     *   the MD5 digest. Old and broken for anything adversarial; fine for a
     *   cache key or an etag somebody else chose. `v` is text (hashed as its
     *   UTF-8) or a [`Bytes`](docs/llm/library.md#bytes) (hashed as the bytes
     *   it is), and **nothing else**: `undefined` or a number throws, in the
     *   four
     */
    JS_CFUNC_MAGIC_DEF("Md5",    1, sys_hash_text, HASH_MD5),
    /* Sha1(v) -> string
     *   likewise, and likewise
     */
    JS_CFUNC_MAGIC_DEF("Sha1",   1, sys_hash_text, HASH_SHA1),
    /* Sha256(v) -> string
     *   **the one to reach for** unless something else decided
     */
    JS_CFUNC_MAGIC_DEF("Sha256", 1, sys_hash_text, HASH_SHA256),
    /* Sha512(v) -> string
     *   when what you are comparing against used it
     */
    JS_CFUNC_MAGIC_DEF("Sha512", 1, sys_hash_text, HASH_SHA512),
    /* Hmac(key, message, [algorithm]) -> string
     *   the keyed digest (RFC 2104) as lower-case hex, `"Sha256"` unless told.
     *   `key` and `message` are text (its UTF-8) or a
     *   [`Bytes`](docs/llm/library.md#bytes), and **nothing else**: a number or
     *   `undefined` is refused rather than signed as the word it spells. For a
     *   signature somebody sent you, **do not compare the answer with `===`**
     *   -- that is what `Verify` is for
     */
    JS_CFUNC_DEF("Hmac", 3, sys_hash_hmac),
    /* Verify(key, message, signature, [algorithm]) -> boolean
     *   whether `signature` is the keyed digest of `message`, compared in
     *   constant time. `signature` is hex (either case) or a
     *   [`Bytes`](docs/llm/library.md#bytes) of the raw digest; text that is
     *   not hex of the right length is `false`, not an error, since it is what
     *   a forged one looks like. Never answers by throwing for a wrong
     *   signature
     */
    JS_CFUNC_DEF("Verify", 4, sys_hash_verify),
};

/* Which algorithm a name means, or -1 with the list said out loud. */
static int hash_kind(JSContext *ctx, JSValueConst v, const char *who)
{
    const char *name = JS_ToCString(ctx, v);
    if (!name)
        return -1;

    for (size_t i = 0; i < G_N_ELEMENTS(HASHES); i++) {
        if (g_ascii_strcasecmp(name, HASHES[i].name) == 0) {
            JS_FreeCString(ctx, name);
            return (int)i;
        }
    }

    GString *list = g_string_new(NULL);
    for (size_t i = 0; i < G_N_ELEMENTS(HASHES); i++)
        g_string_append_printf(list, i ? ", %s" : "%s", HASHES[i].name);

    JS_ThrowTypeError(ctx, "%s: '%s' is not one of %s", who, name, list->str);
    g_string_free(list, TRUE);
    JS_FreeCString(ctx, name);
    return -1;
}

/*
 * What a digest is taken of: text (its UTF-8) or `Bytes`, and nothing else.
 *
 * Converting would answer the digest of the word "undefined" -- a valid-looking
 * checksum, or signature, of nothing. A number is a refusal too: which text it
 * is written as is part of what is hashed, and the caller's to say.
 * The returned pointer is borrowed -- from the `Bytes`, or from `*text`, which
 * the caller frees with `JS_FreeCString` when it is not NULL.
 */
static const uint8_t *hmac_input(JSContext *ctx, JSValueConst v, const char *who,
                                 const char *what, size_t *len, const char **text)
{
    const uint8_t *bytes = bta_bytes_get(v, len);

    *text = NULL;
    if (bytes)
        return bytes;
    if (!JS_IsString(v)) {
        JS_ThrowTypeError(ctx, "%s: the %s is text or Bytes", who, what);
        return NULL;
    }
    *text = JS_ToCStringLen(ctx, len, v);
    return (const uint8_t *)*text;
}

/*
 * The keyed digest of `message`, raw, into `out` (64 bytes is the longest, Sha512).
 * `argv` starts at the key; `alg` is the argument index of the algorithm, which
 * differs between `Hmac` and `Verify`. Answers false with the exception set.
 */
static bool hmac_compute(JSContext *ctx, int argc, JSValueConst *argv, int alg,
                         const char *who, guint8 *out, gsize *outlen)
{
    int kind = HASH_SHA256;

    if (argc > alg && !JS_IsUndefined(argv[alg])) {
        kind = hash_kind(ctx, argv[alg], who);
        if (kind < 0)
            return false;
    }

    size_t      klen = 0, mlen = 0;
    const char *ktext = NULL, *mtext = NULL;
    const uint8_t *key = argc > 0 ? hmac_input(ctx, argv[0], who, "key", &klen, &ktext) : NULL;

    if (!key) {
        if (argc < 1)
            JS_ThrowTypeError(ctx, "%s needs a key and a message", who);
        return false;
    }

    const uint8_t *msg = argc > 1 ? hmac_input(ctx, argv[1], who, "message", &mlen, &mtext) : NULL;
    if (!msg) {
        if (argc < 2)
            JS_ThrowTypeError(ctx, "%s needs a key and a message", who);
        if (ktext)
            JS_FreeCString(ctx, ktext);
        return false;
    }

    GHmac *h = g_hmac_new(HASHES[kind].type, key, klen);
    g_hmac_update(h, msg, (gssize)mlen);
    *outlen = (gsize)g_checksum_type_get_length(HASHES[kind].type);
    g_hmac_get_digest(h, out, outlen);
    g_hmac_unref(h);

    if (ktext)
        JS_FreeCString(ctx, ktext);
    if (mtext)
        JS_FreeCString(ctx, mtext);
    return true;
}

static JSValue sys_hash_hmac(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    guint8 digest[64];
    gsize  n = sizeof digest;

    if (!hmac_compute(ctx, argc, argv, 2, "Hash.Hmac",
                      digest, &n))
        return JS_EXCEPTION;

    static const char hex[] = "0123456789abcdef";
    char out[129];
    for (gsize i = 0; i < n; i++) {
        out[2 * i]     = hex[digest[i] >> 4];
        out[2 * i + 1] = hex[digest[i] & 15];
    }
    out[2 * n] = '\0';
    return JS_NewString(ctx, out);
}

/* A hex digit's value, or -1. */
static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/*
 * Compared in constant time: every byte is looked at whatever the first
 * difference was, so how long this takes says nothing about how many leading
 * bytes of a forged signature were right. `volatile` keeps the compiler from
 * turning the accumulation back into an early exit. **The lengths are compared
 * first and that does leak**, which is fine: a digest's length is public (it is
 * the algorithm's), and a signature of another length is not a near miss.
 */
static bool ct_equal(const guint8 *a, const guint8 *b, gsize n)
{
    volatile guint8 diff = 0;

    for (gsize i = 0; i < n; i++)
        diff |= (guint8)(a[i] ^ b[i]);
    return diff == 0;
}

static JSValue sys_hash_verify(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    guint8 digest[64];
    gsize  n = sizeof digest;

    if (argc < 3 || JS_IsUndefined(argv[2]) || JS_IsNull(argv[2]))
        return JS_ThrowTypeError(ctx, "Hash.Verify(key, message, signature, "
                                      "[algorithm]) needs the signature");

    if (!hmac_compute(ctx, argc, argv, 3,
                      "Hash.Verify",
                      digest, &n))
        return JS_EXCEPTION;

    size_t         slen  = 0;
    const uint8_t *given = bta_bytes_get(argv[2], &slen);

    if (given)                                   /* the raw digest */
        return JS_NewBool(ctx, slen == n && ct_equal(digest, given, n));

    if (!JS_IsString(argv[2]))
        return JS_ThrowTypeError(ctx, "Hash.Verify: the signature is hex text "
                                      "or Bytes");

    const char *text = JS_ToCStringLen(ctx, &slen, argv[2]);
    if (!text)
        return JS_EXCEPTION;

    /* Decode it all and compare once: a signature that is not hex of exactly
     * the right length is a forgery, and `false` -- not a throw -- is the
     * answer a caller can branch on without a try. */
    guint8 raw[64] = { 0 };
    bool   ok = slen == 2 * n;

    for (gsize i = 0; ok && i < n; i++) {
        int hi = hex_digit(text[2 * i]), lo = hex_digit(text[2 * i + 1]);
        if (hi < 0 || lo < 0)
            ok = false;
        else
            raw[i] = (guint8)(hi << 4 | lo);
    }
    JS_FreeCString(ctx, text);

    /* A malformed signature is compared against the zeroes anyway, so the
     * cost does not tell a malformed one from a wrong one. */
    bool same = ct_equal(digest, raw, n);
    return JS_NewBool(ctx, ok && same);
}

/*
 * `File.Hash(path, [algorithm])`: the file's digest, **without loading it**.
 *
 * 64 KB at a time, so the checksum of a video costs 64 KB of memory and not the
 * video. `File.Load` would also work and is what the issue that asked for this
 * offered as the workaround -- but a hash is exactly the operation that wants a
 * file it cannot hold, and a text load would also refuse anything that is not
 * UTF-8, which is most of what gets hashed.
 */
static JSValue sys_file_hash_in(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, GCancellable *cancel)
{
    const char   *path = argc > 0 ? bta_file_path(ctx, argv[0], "File.Hash") : NULL;
    if (!path)
        return JS_ThrowTypeError(ctx, "File.Hash(path, [algorithm]) needs a path");

    int kind = HASH_SHA256;                        /* the one people mean */
    if (argc > 1 && !JS_IsUndefined(argv[1])) {
        kind = hash_kind(ctx, argv[1], "File.Hash");
        if (kind < 0) {
            JS_FreeCString(ctx, path);
            return JS_EXCEPTION;
        }
    }

    FILE *f = g_fopen(path, "rb");
    if (!f) {
        JSValue e = JS_ThrowPlainError(ctx, "File.Hash: cannot read '%s': %s",
                                       path, bta_errno_text(errno));
        JS_FreeCString(ctx, path);
        return e;
    }

    GChecksum *sum = g_checksum_new(HASHES[kind].type);
    guchar     buf[65536];
    size_t     got;
    bool       stopped = false;

    /* Asked between two blocks, so a stop reaches a video's hash within one
     * 64 KB read -- the work a task is given this for. */
    while (!(stopped = cancel && g_cancellable_is_cancelled(cancel)) &&
           (got = fread(buf, 1, sizeof buf, f)) > 0)
        g_checksum_update(sum, buf, got);

    bool failed = !stopped && ferror(f) != 0;
    fclose(f);

    if (stopped) {
        g_checksum_free(sum);
        JS_FreeCString(ctx, path);
        return JS_ThrowPlainError(ctx, "File.Hash: cancelled");
    }
    if (failed) {
        JSValue e = JS_ThrowPlainError(ctx, "File.Hash: cannot read '%s': %s",
                                       path, bta_errno_text(errno));
        g_checksum_free(sum);
        JS_FreeCString(ctx, path);
        return e;
    }

    JSValue out = JS_NewString(ctx, g_checksum_get_string(sum));
    g_checksum_free(sum);
    JS_FreeCString(ctx, path);
    return out;
}
BTA_CANCEL_SCOPED(sys_file_hash, "File.Hash")

/* ------------------------------------------------------------------ init */

/*
 * The same `Environment`, with the two doors that change the process taken
 * off: `Set` and the `CurrentDirectory` setter.  A worker reads what it was
 * started with -- and `CurrentDirectory` is the one fact that is snapshotted
 * rather than live, because a `chdir` on the main thread is process state the
 * worker must not follow halfway through a relative path.
 */
void bta_sys_env_readonly(JSContext *ctx, JSValue global)
{
    JSValue env = JS_GetPropertyStr(ctx, global, "Environment");
    JSAtom  atom;

    if (!JS_IsObject(env)) {
        JS_FreeValue(ctx, env);
        return;
    }

    atom = JS_NewAtom(ctx, "Set");
    JS_DeleteProperty(ctx, env, atom, 0);
    JS_FreeAtom(ctx, atom);

    atom = JS_NewAtom(ctx, "CurrentDirectory");
    JS_DeleteProperty(ctx, env, atom, 0);
    JS_FreeAtom(ctx, atom);

    char *cwd = g_get_current_dir();
    JS_DefinePropertyValueStr(ctx, env, "CurrentDirectory",
                              JS_NewString(ctx, cwd),
                              JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
    g_free(cwd);
    JS_FreeValue(ctx, env);
}

void bta_sys_init(JSContext *ctx, JSValue global)
{
    JSValue file = JS_NewObject(ctx);
    /* Load(path, [cancellable]) -> string
     *   the whole file as a string. **Throws if it cannot be read**, and the
     *   message names the file: there is no `null` to test for and no silent
     *   empty string. A **UTF-8 BOM is dropped** and a **UTF-16LE/BE or
     *   UTF-32LE/BE BOM is decoded**, so a `.btp`, `.form` or source file
     *   written by Notepad or PowerShell reads as the text it is; bytes with no
     *   BOM are returned unchanged. `LoadBytes` is the byte-for-byte road. A
     *   `Cancellable` last ends a read that is stuck
     */
    JS_SetPropertyStr(ctx, file, "Load",   JS_NewCFunction(ctx, sys_file_load, "Load", 2));
    /* Save(path, text)
     *   writes it **atomically** — a temporary beside it, renamed over — so a
     *   failed write leaves the old file intact and a reader never sees half
     *   a file. On Windows a read-only target is refused; elsewhere the
     *   folder's permission decides, as a rename does, and a read-only file
     *   in a writable folder is replaced
     */
    JS_SetPropertyStr(ctx, file, "Save",   JS_NewCFunction(ctx, sys_file_save, "Save", 2));
    /* Append(path, text)
     *   adds `text` to the end, and creates the file when it is not there. A
     *   log or a CSV written line by line wants this: `Save(path, Load(path)
     *   + line)` is the whole file through memory for every line, and a
     *   window in which another writer's line is overwritten
     */
    JS_SetPropertyStr(ctx, file, "Append",
                      JS_NewCFunction(ctx, sys_file_append, "Append", 2));
    /* Delete(path)
     *   a file, or an **empty** directory. Throws on failure. On Windows a
     *   delete refused because another program holds the path a moment -- the
     *   antivirus or OneDrive right after it was written -- is tried again for
     *   up to a second; a read-only file or directory is refused at once,
     *   and a directory that is not empty is never taken. Elsewhere the
     *   folder's permission decides, as `unlink` does: a read-only file in a
     *   writable folder goes
     */
    JS_SetPropertyStr(ctx, file, "Delete", JS_NewCFunction(ctx, sys_file_delete, "Delete", 1));
    /* Info(path, [cancellable]) -> { Size, Modified, Type, Icon, IsDir }
     *   `{ Size, Modified, Type, Icon, IsDir }`, or `null`. `.Type` is a
     *   content type you can test (`"image/png"`), `.Icon` is the name the
     *   desktop draws for that kind of file, and `.Modified` is a real
     *   `Date`, to the millisecond. Where the platform has no shared MIME
     *   database, the common media types are answered from the extension
     *   instead of a bare `.pdf`. A `Cancellable` last ends a query that
     *   is stuck, and throws rather than answering `null`
     */
    JS_SetPropertyStr(ctx, file, "Info",
                      JS_NewCFunction(ctx, sys_file_info, "Info", 2));
    /* Watch(path, callback) -> { Stop }
     *   `callback(event, path)` — `"Changed"`, `"Created"`, `"Deleted"` — and
     *   answers something with a `Stop()`. A save is reported once as
     *   `"Changed"`: a deletion the monitor reports before a replacement is
     *   held for a moment and becomes that one change -- as does a `Created`
     *   for a path that was already there -- while a path still gone is
     *   `"Deleted"` after the moment
     */
    JS_SetPropertyStr(ctx, file, "Watch",
                      JS_NewCFunction(ctx, sys_file_watch, "Watch", 2));
    /* Copy(from, to, [cancellable])
     *   **byte for byte**, so it works on images; refuses to clobber. A
     *   `Cancellable` last stops a large copy part way
     */
    JS_SetPropertyStr(ctx, file, "Copy",
                      JS_NewCFunction(ctx, sys_file_copy, "Copy", 3));
    /* Trash(path, [cancellable])
     *   to the desktop's trash, whole for a folder. Throws where there is no
     *   trash. A `Cancellable` last stops it
     */
    JS_SetPropertyStr(ctx, file, "Trash",
                      JS_NewCFunction(ctx, sys_file_trash, "Trash", 2));
    /* Rename(from, to)
     *   also moves; refuses to clobber. On Windows a rename refused because
     *   another program holds the file a moment -- the antivirus or OneDrive
     *   right after it was written -- is tried again for up to a second
     */
    JS_SetPropertyStr(ctx, file, "Rename", JS_NewCFunction(ctx, sys_file_rename, "Rename", 2));
    /* Hash(path, [algorithm], [cancellable]) -> string
     *   the checksum as hex, `"Sha256"` unless told — see
     *   [`Hash`](docs/reference/globals/Hash.md). **Read in blocks**, so a
     *   video costs 64 KB of memory and not the video. A `Cancellable` last
     *   stops it between two blocks
     */
    JS_SetPropertyStr(ctx, file, "Hash",
                      JS_NewCFunction(ctx, sys_file_hash, "Hash", 3));
    /* LoadBytes(path, [cancellable]) -> Bytes
     *   the whole file as [`Bytes`](docs/llm/library.md#bytes), untouched —
     *   what `Load` cannot do, since it answers text. A `Cancellable` last
     *   ends a read that is stuck
     */
    JS_SetPropertyStr(ctx, file, "LoadBytes",
                      JS_NewCFunction(ctx, sys_file_load_bytes, "LoadBytes", 2));
    /* SaveBytes(path, bytes)
     *   those bytes, exactly; the pair of `LoadBytes`
     */
    JS_SetPropertyStr(ctx, file, "SaveBytes",
                      JS_NewCFunction(ctx, sys_file_save_bytes, "SaveBytes", 2));
    /* Exists(path) -> boolean
     *   `false` for anything that is not a string, rather than asking about a
     *   file called `undefined`
     */
    JS_SetPropertyStr(ctx, file, "Exists",
                      JS_NewCFunctionMagic(ctx, sys_file_test, "Exists", 1,
                                           JS_CFUNC_generic_magic, FT_EXISTS));
    /* IsDir(path) -> boolean
     *   whether it is a directory — the question to ask before
     *   [`Directory`](docs/reference/globals/Directory.md)'s three verbs,
     *   which throw on anything else
     */
    JS_SetPropertyStr(ctx, file, "IsDir",
                      JS_NewCFunctionMagic(ctx, sys_file_test, "IsDir", 1,
                                           JS_CFUNC_generic_magic, FT_ISDIR));

    JS_SetPropertyStr(ctx, global, "File", file);

    /* Path: arithmetic on the letters of a path, asking nothing of the disk.
     * What reads, writes or asks the disk is on `File` and `Directory`. */
    JSValue path = JS_NewObject(ctx);
    /* Join(...parts) -> string
     *   one path out of pieces, with the separator the platform uses, **and
     *   normalised**: `.` and `..` are worked out by the letters, so
     *   `Join(root, "../../etc/x")` answers `/etc/x` -- a name that is data
     *   cannot hide where it leads. Whether it is still inside is
     *   `Within(path, root)`. It **concatenates**: a piece that is itself
     *   absolute does not replace the ones before it, so ask
     *   `IsAbsolute(path)` when a path may already stand on its own. A
     *   relative path keeps the `..` it cannot climb out of; nothing is asked
     *   of the disk, so `..` after a link goes back up the name
     */
    JS_SetPropertyStr(ctx, path, "Join",   JS_NewCFunction(ctx, sys_file_join, "Join", 2));
    /* Absolute(path) -> string
     *   the path resolved against the working directory
     */
    JS_SetPropertyStr(ctx, path, "Absolute",
                      JS_NewCFunction(ctx, sys_file_absolute, "Absolute", 1));
    /* IsAbsolute(path) -> boolean
     *   whether the path stands on its own, by the **platform's** rule and not
     *   by a leading slash: `/x` on POSIX; `C:\x`, `C:/x` and a UNC share on
     *   Windows, where `C:` and `C:x` are drive-relative. Purely lexical, so a
     *   path that does not exist yet answers like any other
     */
    JS_SetPropertyStr(ctx, path, "IsAbsolute",
                      JS_NewCFunction(ctx, sys_file_is_absolute, "IsAbsolute", 1));
    /* Within(path, root) -> boolean
     *   whether `path` is `root` or under it, by whole path components —
     *   `/a/proj2` is **not** inside `/a/proj`
     */
    JS_SetPropertyStr(ctx, path, "Within",
                      JS_NewCFunction(ctx, sys_file_within, "Within", 2));
    /* Relative(path, root) -> string
     *   `path` with `root` taken off, written with `/` on every platform; the
     *   path unchanged when there is no relative spelling, and `""` for the
     *   root itself
     */
    JS_SetPropertyStr(ctx, path, "Relative",
                      JS_NewCFunction(ctx, sys_file_relative, "Relative", 2));
    /* IsExtension(path, ext) -> boolean
     *   whether the name ends in that extension, **case-insensitively**.
     *   `"js"` and `".js"` are both taken, and a suffix like `"tar.gz"` is
     *   refused: the extension is what
     *   [`Extension`](docs/reference/globals/Path.md) answers, which
     *   stops at the last dot
     */
    JS_SetPropertyStr(ctx, path, "IsExtension",
                      JS_NewCFunction(ctx, sys_file_is_extension, "IsExtension", 2));

    /* One line each and not a loop over a table of names: the signature
     * comment above a line is what the IDE's completion shows, and a loop has
     * nowhere to write four of them. */
    /* Name(path) -> string
     *   `/a/b/c.js` → `c.js`
     */
    JS_SetPropertyStr(ctx, path, "Name",
                      JS_NewCFunctionMagic(ctx, sys_path_part, "Name", 1,
                                           JS_CFUNC_generic_magic, BTA_PATH_NAME));
    /* Parent(path) -> string
     *   `/a/b/c.js` → `/a/b`: the folder the path is in. Was
     *   `File.Parent`, and before it `File.Directory`, which read as the
     *   `Directory` global
     */
    JS_SetPropertyStr(ctx, path, "Parent",
                      JS_NewCFunctionMagic(ctx, sys_path_part, "Parent", 1,
                                           JS_CFUNC_generic_magic, BTA_PATH_DIR));
    /* Extension(path) -> string
     *   `js` — no dot, `""` when there is none
     */
    JS_SetPropertyStr(ctx, path, "Extension",
                      JS_NewCFunctionMagic(ctx, sys_path_part, "Extension", 1,
                                           JS_CFUNC_generic_magic, BTA_PATH_EXT));
    /* Stem(path) -> string
     *   `/a/b/c.js` → `c`: the name without its extension. Was
     *   `File.Stem`, and before it `File.BaseName`, which everywhere else is
     *   the name *with* it
     */
    JS_SetPropertyStr(ctx, path, "Stem",
                      JS_NewCFunctionMagic(ctx, sys_path_part, "Stem", 1,
                                           JS_CFUNC_generic_magic, BTA_PATH_STEM));
    JS_SetPropertyStr(ctx, global, "Path", path);

    JSValue hash = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, hash, hash_props, G_N_ELEMENTS(hash_props));
    JS_SetPropertyStr(ctx, global, "Hash", hash);

#ifndef BTA_HEADLESS
    JSValue screen = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, screen, screen_props, G_N_ELEMENTS(screen_props));
    JS_SetPropertyStr(ctx, global, "Screen", screen);
#endif

    JSValue dir = JS_NewObject(ctx);
    /* List(path, [pattern], [cancellable]) -> string[]
     *   the **names**, sorted, with no `.` or `..` — what a tree of one
     *   folder shows. A `Cancellable` last stops the listing
     */
    JS_SetPropertyStr(ctx, dir, "List", JS_NewCFunction(ctx, sys_dir_list, "List", 3));
    /* Files(path, [options], [cancellable]) -> string[]
     *   the **full paths** of the files, sorted. A folder it cannot read
     *   throws, as `List` does; one met on the way down is skipped. A
     *   `Cancellable` last stops the walk
     *   @options Pattern, Recursive
     */
    JS_SetPropertyStr(ctx, dir, "Files",
                      JS_NewCFunctionMagic(ctx, sys_dir_walk, "Files", 3,
                                           JS_CFUNC_generic_magic, 0));
    /* Folders(path, [options], [cancellable]) -> string[]
     *   the same for the directories
     *   @options Pattern, Recursive
     */
    JS_SetPropertyStr(ctx, dir, "Folders",
                      JS_NewCFunctionMagic(ctx, sys_dir_walk, "Folders", 3,
                                           JS_CFUNC_generic_magic, 1));
    /* Make(path)
     *   creates it **and any missing parent**, so there is no loop to write
     */
    JS_SetPropertyStr(ctx, dir, "Make", JS_NewCFunction(ctx, sys_dir_make, "Make", 1));
    /* Copy(from, to, [options], [cancellable])
     *   a whole tree. A symbolic link inside it is copied as a link, as
     *   `cp -R` does; `from` itself may be one. `{ FollowLinks: true }`
     *   copies what each link points at instead, for a copy that must stand
     *   on its own, and refuses a link that leads back into the copy. A
     *   `Cancellable` last stops it part way, leaving what was copied
     *   @options FollowLinks
     */
    JS_SetPropertyStr(ctx, dir, "Copy", JS_NewCFunction(ctx, sys_dir_copy, "Copy", 4));
    /* Delete(path, [recursive], [cancellable])
     *   an **empty** directory, or with `recursive` true it and everything
     *   under it — the shape of .NET's `Directory.Delete(path, recursive)`.
     *   **Platform-normal**: a read-only file or directory on Windows, or a
     *   folder without write permission on POSIX, is refused;
     *   `Directory.DeleteTree` is the force variant. A symbolic link in the
     *   tree is deleted, never followed: what it points at stays. A
     *   `Cancellable` last stops it part way, leaving what was not yet deleted
     */
    JS_SetPropertyStr(ctx, dir, "Delete",
                      JS_NewCFunction(ctx, sys_dir_delete, "Delete", 3));
    /* DeleteTree(path, [cancellable])
     *   it and everything under it — the force one, and the reason it has a
     *   name of its own rather than a flag. A read-only file or directory on
     *   Windows and a folder without write permission on POSIX are taken; one
     *   that cannot go is named in the error. A symbolic link in the tree is
     *   deleted, never followed: what it points at stays, as with `rm -rf`. A
     *   `Cancellable` last stops it part way, leaving what was not yet deleted
     */
    JS_SetPropertyStr(ctx, dir, "DeleteTree",
                      JS_NewCFunction(ctx, sys_dir_delete_tree, "DeleteTree", 2));
    JS_SetPropertyStr(ctx, global, "Directory", dir);

    /* `Run` and `Wait`, as `Privilege` has them. `Exec` was itself the call
     * until the second audit of the language (2026-12-01): the one global a
     * program called, whose signature nothing published -- completion offered
     * `Exec.` and nothing but `Wait`. A call of the object now names `Run`
     * (`bta_call_replacement_for`). */
    JSValue exec = JS_NewObject(ctx);
    /* Run(argv, [options], [onLine], [onExit]) -> Process
     *   starts a child and answers a handle at once: `ProcessId`, `Running`,
     *   `ExitCode`, `TimedOut`, `Stop()`, `Kill()`, `Write(text)`,
     *   `CloseInput()`. **`argv` is an array, never a shell string.**
     *   `onLine(line)` is called per line as the child prints, stdout and
     *   stderr merged unless `{ Stderr: "separate" }`; `onExit(code)` once
     *   both pipes are done, so everything printed has arrived. `options` is
     *   told from a callback by being an object, so it may be left out. A
     *   bare command name is looked up on the PATH the child is given -- the
     *   options' `Environment` one when there is one, else the program's
     *   @options Directory, Environment, Timeout, KillAfter, Stderr, Control
     */
    JS_SetPropertyStr(ctx, exec, "Run",
                      JS_NewCFunction(ctx, sys_exec, "Run", 4));
    /* Wait(argv, [options], [cancellable]) -> { ExitCode, Output }
     *   runs it and **waits**, answering what it printed: `{ ExitCode, Output
     *   }`. It blocks the main loop, so it is for programs that answer in
     *   milliseconds -- `msgfmt`, `git rev-parse`, `which` -- and never for
     *   one that might sit there; `Input` is the text or `Bytes` the child
     *   reads, which is what makes `Exec.Wait(["sort"], { Input: text })` a
     *   filter. **With no `Timeout` it gives up after 30 s** — a frozen window
     *   is no place for a default that never ends — and `Timeout: 0` is the
     *   explicit *wait forever*. A `Cancellable` last ends the child when
     *   raised, and raised already starts none; in a task,
     *   `this.Cancellable` is how `Stop` reaches it. Here as in `Run`, a bare
     *   command name is looked up on the PATH the child is given -- the
     *   options' `Environment` one when there is one, else the program's --
     *   with a relative entry read from `Directory`; one not found there
     *   throws `no such file or directory`
     *   @options Directory, Environment, Timeout, KillAfter, Stderr, Input
     */
    JS_SetPropertyStr(ctx, exec, "Wait",
                      JS_NewCFunction(ctx, sys_exec_wait, "Wait", 3));
    /* Open(argv, [options]) -> Session
     *   starts a program that answers questions and keeps it: `Ask(text)`
     *   writes a line and waits for the line it answers, in place -- in the
     *   window and in a `Task` alike, which `Run`'s callbacks are not -- so a
     *   caller asking hundreds of questions starts one process, not hundreds.
     *   Also `Write`, `ReadLine`, `CloseInput`, `Close()` (its exit code),
     *   `Kill()`, `Running`, `ExitCode`, `ProcessId`, `TimedOut`. `Timeout` is
     *   each call's deadline, 30 s unless set (`0` waits forever); **a call that
     *   does not end in time, is cancelled or is stopped with its task ends
     *   the program**, since its late answer would be read as the next one's.
     *   stderr is not read. A bare command name is looked up as `Run` and
     *   `Wait` do
     *   @options Directory, Environment, Timeout, KillAfter
     */
    JS_SetPropertyStr(ctx, exec, "Open",
                      JS_NewCFunction(ctx, sys_exec_open, "Open", 2));
    exec_session_install(ctx);
    JS_SetPropertyStr(ctx, global, "Exec", exec);

    /* The clock a duration is measured on, held by rad.js for `Stopwatch` and
     * then taken away with the rest of the raw primitives. */
    JS_SetPropertyStr(ctx, global, "monotonic",
                      JS_NewCFunction(ctx, js_monotonic, "monotonic", 0));

    JS_SetPropertyStr(ctx, global, "setTimeout",
                      JS_NewCFunctionMagic(ctx, sys_set_timer, "setTimeout", 2,
                                           JS_CFUNC_generic_magic, 0));
    JS_SetPropertyStr(ctx, global, "setInterval",
                      JS_NewCFunctionMagic(ctx, sys_set_timer, "setInterval", 2,
                                           JS_CFUNC_generic_magic, 1));
    JS_SetPropertyStr(ctx, global, "clearTimeout",
                      JS_NewCFunction(ctx, sys_clear_timer, "clearTimeout", 1));
    JS_SetPropertyStr(ctx, global, "clearInterval",
                      JS_NewCFunction(ctx, sys_clear_timer, "clearInterval", 1));

    JSValue env = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, env, env_props, G_N_ELEMENTS(env_props));

    /*
     * Read once and published as values, because none of them can change while
     * the process runs: a getter for a constant is ceremony, and a program that
     * reports where it ran reads all of them at once anyway.
     *
     * The three directories are named alike on purpose -- `CurrentDirectory` is
     * the one that moves, and it looks like the two that do not.
     */
    /* HomeDirectory
     *   the user's home
     */
    JS_SetPropertyStr(ctx, env, "HomeDirectory", JS_NewString(ctx, g_get_home_dir()));
    /* TempDirectory
     *   where a temporary file belongs
     */
    JS_SetPropertyStr(ctx, env, "TempDirectory", JS_NewString(ctx, g_get_tmp_dir()));
    /* UserName
     *   who is running it
     */
    JS_SetPropertyStr(ctx, env, "UserName", JS_NewString(ctx, g_get_user_name()));
    /* HostName
     *   and on which machine
     */
    JS_SetPropertyStr(ctx, env, "HostName", JS_NewString(ctx, g_get_host_name()));
    /* The pid: what names a scratch directory so two runs of the same tool do
     * not edit each other's files -- which the test suite passes by hand today,
     * because there was nothing to read it from. */
    /* ProcessId
     *   this process's id, for a scratch name that two runs will not share
     */
    JS_SetPropertyStr(ctx, env, "ProcessId", JS_NewInt32(ctx, (int32_t)getpid()));
    /* How wide to build, which is the one number `-j` wants. */
    /* ProcessorCount
     *   how many cores — for the `-j` of a build, and little else
     */
    JS_SetPropertyStr(ctx, env, "ProcessorCount",
                      JS_NewInt32(ctx, (int32_t)g_get_num_processors()));

    /* Platform
     *   the build's platform tag: `"linux"`, `"windows"` or `"macos"`, the
     *   same word a source file's suffix carries (`Foo.linux.js`); `""` on a
     *   system none of them names. Unlike `OS`, this is the build's own tag
     *   and not `uname`'s word for the machine
     */
    JS_SetPropertyStr(ctx, env, "Platform", JS_NewString(ctx, bta_platform()));

#ifdef G_OS_WIN32
    {
        /* The same two questions `uname` answers, asked of GLib: POSIX has
         * `uname` and Windows has this. */
        char *name    = g_get_os_info(G_OS_INFO_KEY_NAME);
        char *version = g_get_os_info(G_OS_INFO_KEY_VERSION);

        /* OS
         *   which operating system
         */
        JS_SetPropertyStr(ctx, env, "OS",
                          JS_NewString(ctx, name ? name : "Windows"));
        /* OSVersion
         *   and which version of it
         */
        JS_SetPropertyStr(ctx, env, "OSVersion",
                          JS_NewString(ctx, version ? version : ""));
        g_free(name);
        g_free(version);
    }
#else
    struct utsname sys;
    if (uname(&sys) == 0) {
        /* OS
         *   which operating system
         */
        JS_SetPropertyStr(ctx, env, "OS", JS_NewString(ctx, sys.sysname));
        /* OSVersion
         *   and which version of it
         */
        JS_SetPropertyStr(ctx, env, "OSVersion", JS_NewString(ctx, sys.release));
    } else {
        /* OS
         *   which operating system
         */
        JS_SetPropertyStr(ctx, env, "OS", JS_NewString(ctx, ""));
        /* OSVersion
         *   and which version of it
         */
        JS_SetPropertyStr(ctx, env, "OSVersion", JS_NewString(ctx, ""));
    }
#endif

    JS_SetPropertyStr(ctx, global, "Environment", env);

#ifndef BTA_HEADLESS
    JSValue dialog = JS_NewObject(ctx);
    /* OpenFolder(title, [options], callback)
     *   for a directory. Was `SelectFolder`; the four choosers are named as
     *   the desktop names them: `OpenFile`, `OpenFiles`, `SaveFile`,
     *   `OpenFolder`
     *   @options Folder, Name, Filters
     */
    JS_SetPropertyStr(ctx, dialog, "OpenFolder",
                      JS_NewCFunctionMagic(ctx, sys_dialog, "OpenFolder", 2,
                                           JS_CFUNC_generic_magic, DLG_FOLDER));
    /* OpenFile(title, [options], callback)
     *   the file chooser, for something that exists
     *   @options Folder, Name, Filters
     */
    JS_SetPropertyStr(ctx, dialog, "OpenFile",
                      JS_NewCFunctionMagic(ctx, sys_dialog, "OpenFile", 2,
                                           JS_CFUNC_generic_magic, DLG_FILE));
    /* OpenFiles(title, [options], callback)
     *   the file chooser letting several be picked at once: the callback is
     *   handed **an array of paths**, and is not called when the person
     *   cancels. The same options as `OpenFile`
     *   @options Folder, Name, Filters
     */
    JS_SetPropertyStr(ctx, dialog, "OpenFiles",
                      JS_NewCFunctionMagic(ctx, sys_dialog, "OpenFiles", 2,
                                           JS_CFUNC_generic_magic, DLG_FILES));
    /* SaveFile(title, [options], callback)
     *   the same, for somewhere to write
     *   @options Folder, Name, Filters
     */
    JS_SetPropertyStr(ctx, dialog, "SaveFile",
                      JS_NewCFunctionMagic(ctx, sys_dialog, "SaveFile", 2,
                                           JS_CFUNC_generic_magic, DLG_SAVE));
    /* Color(title, [options], callback)
     *   the desktop's colour chooser, opening on `{ Current }` (a CSS colour)
     *   when given -- the shape every dialog here has. Answers an
     *   `rgb(…)`/`rgba(…)` string — **exactly what
     *   [`Background`](docs/reference/widgets/Widget.md#how-it-looks) and
     *   `Painter.Color` take**
     *   @options Current
     */
    JS_SetPropertyStr(ctx, dialog, "Color",
                      JS_NewCFunction(ctx, sys_color_dialog, "Color", 3));
    /* Font(title, [options], callback)
     *   the desktop's font chooser, opening on `{ Current }` (a Pango
     *   description) when given. Answers a Pango description — **exactly what
     *   [`Font`](docs/reference/widgets/Widget.md#how-it-looks) takes** — or
     *   nothing when the person cancels
     *   @options Current
     */
    JS_SetPropertyStr(ctx, dialog, "Font",
                      JS_NewCFunction(ctx, sys_font_dialog, "Font", 3));
    JS_SetPropertyStr(ctx, global, "Dialog", dialog);
#endif

#ifndef BTA_HEADLESS
    JSValue clipboard = JS_NewObject(ctx);
    /* Copy(text)
     *   **immediate**: the text is on the clipboard when the call returns. An
     *   empty string empties the clipboard on Windows, where GTK cannot serve
     *   empty text to another program; `Paste` answers `""` either way.
     */
    JS_SetPropertyStr(ctx, clipboard, "Copy",
                      JS_NewCFunction(ctx, sys_clip_copy, "Copy", 1));
    /* Paste(callback)
     *   `callback(text)` — **a callback, and it has to be**
     */
    JS_SetPropertyStr(ctx, clipboard, "Paste",
                      JS_NewCFunction(ctx, sys_clip_paste, "Paste", 1));
    /* CopyImage(bytes)
     *   **immediate**: the image is on the clipboard when the call returns.
     *   `bytes` is an image GDK decodes — a PNG, a JPEG — and
     *   `QrView.ToPng()` and `DrawingArea.ToPng()` answer with exactly that
     */
    JS_SetPropertyStr(ctx, clipboard, "CopyImage",
                      JS_NewCFunction(ctx, sys_clip_copy_image, "CopyImage", 1));
    /* PasteImage(callback)
     *   `callback(bytes)` with a PNG as [`Bytes`](docs/reference/globals/Bytes.md),
     *   or `null` when the clipboard holds no image
     */
    JS_SetPropertyStr(ctx, clipboard, "PasteImage",
                      JS_NewCFunction(ctx, sys_clip_paste_image, "PasteImage", 1));
    JS_SetPropertyStr(ctx, global, "Clipboard", clipboard);
#endif
}

/*
 * What is still owed an answer.
 *
 * Three kinds, and they are the three that can call back into JS after the code
 * that asked for them has returned: a child still running, a timer still armed,
 * a file still watched.  A console project whose `main` returns with none of
 * them has nothing left to do and ends; one that spawned a child waits for it
 * without being told to.
 *
 * The dialogs and the clipboard are not counted: they belong to a window, and a
 * project with a window is not the one asking.
 */
guint bta_sys_pending(void)
{
    return g_list_length(exec_jobs) + g_list_length(watch_jobs)
           + (timers ? g_hash_table_size(timers) : 0);
}

void bta_sys_cleanup(void)
{
    /* Anything outliving the runtime would leave its callbacks referenced
     * after the context dies, which JS_FreeRuntime asserts on. */
    while (exec_jobs) {
        ExecJob *job = exec_jobs->data;
        g_cancellable_cancel(job->cancel);
        exec_job_free(job);
    }
    while (watch_jobs)
        watch_job_free(watch_jobs->data);
    while (paste_jobs) {
        PasteJob *job = paste_jobs->data;

        /* The read is cancelled and the job dropped; the completion answers
         * into a pointer it only compares, never reads. */
        g_cancellable_cancel(job->cancel);
        paste_job_free(job);
    }
    while (dialog_jobs) {
        DialogJob *job = dialog_jobs->data;

        g_cancellable_cancel(job->cancel);
        dialog_job_free(job);
    }

    if (timers) {
        /* Snapshot the ids: removing a source runs timer_destroy, which
         * mutates the table we would otherwise be iterating. */
        GList *ids = g_hash_table_get_keys(timers);
        for (GList *l = ids; l; l = l->next)
            g_source_remove(GPOINTER_TO_UINT(l->data));
        g_list_free(ids);

        g_hash_table_destroy(timers);
        timers = NULL;
    }
}

/*
 * Application.HasCommand(name): is there such a program on the PATH?
 *
 * The same question `HasIcon` answers about an icon, and it exists for the same
 * reason: only whoever picks the name can choose a fallback.  An application that
 * hands a file to an external tool has to be able to offer the one that is
 * installed rather than the one it was written against -- and `Exec` **throws**
 * when the program is not there, so without this the only way to find out is to
 * try it and catch, which is an exception used as a question.
 *
 * A path with a separator in it is answered by looking at the file, so a command
 * somebody configured by hand ("/opt/poedit/bin/poedit") is checked too.
 */
JSValue bta_application_has_command(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    const char *name = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!name)
        return JS_ThrowTypeError(ctx, "HasCommand(name) expects a name");

    bool has;
    if (strchr(name, G_DIR_SEPARATOR)) {
        has = g_file_test(name, G_FILE_TEST_IS_EXECUTABLE) &&
              !g_file_test(name, G_FILE_TEST_IS_DIR);
    } else {
        char *found = g_find_program_in_path(name);
        has = found != NULL;
        g_free(found);
    }

    JS_FreeCString(ctx, name);
    return JS_NewBool(ctx, has);
}
