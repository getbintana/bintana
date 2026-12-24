/*
 * Console -- the terminal this program was started from: its three streams,
 * and what they are connected to.
 *
 *     Console.WriteLine("3 files");                // the program's output, a line
 *     const name = Console.ReadLine();             // a line typed, or piped in
 *     const all  = Console.ReadAll();              // a filter's whole input
 *     Console.Write("Saving… ");                   // stdout, no newline
 *     Console.Error("no such file: " + path);      // stderr, no prefix
 *     Console.Status(`${done} of ${total}`);       // one line, rewritten
 *     if (Console.OutputIsTerminal) …                    // a person, or a pipe?
 *
 * **Two things and not one.** `Console` is the program talking to the
 * terminal: its output (`WriteLine`, `Write`), what it tells the person at it
 * (`Error`, `Status`), what it reads, and the facts that decide whether colour
 * or a progress line make sense. `Logger` is the diagnosis -- a level, a
 * prefix, a target that may be a journal or a file. `print`, the bare line
 * writer this runtime started with, is gone: `WriteLine` is the line, and
 * `Runtime.Replacements` says so to a program that still calls it. The
 * widget `Terminal` is the other side of the same word: a terminal *inside* a
 * window.
 *
 * **One stdio, shared.** Every write here goes through the C library's
 * `stdout`/`stderr` and is flushed at once -- the same `FILE`s `Logger`
 * writes to -- so the order the program wrote in is the order a pipe or a
 * terminal sees. A second buffer (`write(1, …)` beside `printf`) would let a
 * later `WriteLine` overtake an earlier `Write`. A `Task`'s thread has the
 * writing half (`bta_console_init_worker`); the status line's state is under a
 * mutex for it.
 *
 * **The status line lives on stderr**, the way `curl` and `ffmpeg` keep their
 * progress there: `tool > out.txt` still shows it, and the file gets none of
 * it. It is drawn only when stderr is a terminal, is cut to the terminal's
 * width so it never wraps (a wrapped line cannot be rewritten with `\r`), and
 * is erased with spaces rather than an escape sequence, which every console
 * understands. `Logger` and the writes here call
 * `bta_console_before` and `bta_console_after`: the status line is taken off before the line is
 * written and put back under it, so a log scrolls past above a progress line
 * instead of being written over it (`bta_console_before`/`_after`).
 *
 * **Reading blocks.** `ReadLine` and `ReadAll` wait for the input as
 * `Exec.Wait` waits for a child: right for a tool with a `main`, a frozen
 * window in an application with one. A terminal's input ends with Ctrl+D
 * (Ctrl+Z then Enter on Windows).
 *
 * **Windows.** The console's input is read with `ReadConsoleW` and converted,
 * because the C library reads it in the console's code page; colour needs the
 * console's virtual-terminal mode, asked for once and answered by `Colors`.
 */

#include "bta.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef G_OS_WIN32
#include <windows.h>
#include <fcntl.h>
#include <io.h>
/* Older MinGW headers lack it; the value is the console API's. */
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#else
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

/* ------------------------------------------------------------ the streams */

static bool stream_is_terminal(int fd)
{
#ifdef G_OS_WIN32
    DWORD  mode;
    HANDLE h = GetStdHandle(fd == 0 ? STD_INPUT_HANDLE
                            : fd == 1 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    return h && h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode);
#else
    return isatty(fd) == 1;
#endif
}

/* The columns of whichever stream is a terminal, stdout first; 0 for none. */
static int terminal_width(void)
{
#ifdef G_OS_WIN32
    static const DWORD which[] = { STD_OUTPUT_HANDLE, STD_ERROR_HANDLE };
    for (size_t i = 0; i < G_N_ELEMENTS(which); i++) {
        CONSOLE_SCREEN_BUFFER_INFO info;
        HANDLE h = GetStdHandle(which[i]);
        if (h && h != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(h, &info))
            return info.srWindow.Right - info.srWindow.Left + 1;
    }
    return 0;
#else
    static const int fds[] = { 1, 2, 0 };
    for (size_t i = 0; i < G_N_ELEMENTS(fds); i++) {
        struct winsize ws;
        if (isatty(fds[i]) && ioctl(fds[i], TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
            return ws.ws_col;
    }
    return 0;
#endif
}

#ifdef G_OS_WIN32
/* Virtual-terminal processing on one output handle: what makes `\x1b[1m`
 * bold rather than five characters. Asked once per handle. */
static bool win_vt(DWORD which)
{
    DWORD  mode;
    HANDLE h = GetStdHandle(which);
    if (!h || h == INVALID_HANDLE_VALUE || !GetConsoleMode(h, &mode))
        return false;
    if (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING)
        return true;
    return SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
}
#endif

/*
 * Whether a style can be drawn: **both** stdout and stderr are terminals, so
 * no escape sequence ever lands in a file whichever of the two the program
 * writes a styled line to; `NO_COLOR` is not set (https://no-color.org); and
 * the terminal is not `dumb`.
 */
static bool colors_on(void)
{
    if (!stream_is_terminal(1) || !stream_is_terminal(2))
        return false;
    const char *no = g_getenv("NO_COLOR");
    if (no && *no)
        return false;
    const char *term = g_getenv("TERM");
    if (term && !strcmp(term, "dumb"))
        return false;
#ifdef G_OS_WIN32
    static int vt = -1;
    if (vt < 0)
        vt = win_vt(STD_OUTPUT_HANDLE) && win_vt(STD_ERROR_HANDLE);
    return vt == 1;
#else
    return true;
#endif
}

/* ------------------------------------------------------- the status line */

/* The status line's state, shared by the main thread and a `Task`'s, which
 * write lines too: every reader and writer of these three holds the lock. */
static GMutex status_lock;
static char  *status_text;         /* what is drawn, as drawn (cut to fit) */
static long   status_chars;        /* its length in characters */
static bool   out_midline;         /* stdout's last write did not end a line */

static void spaces(FILE *f, long n)
{
    while (n-- > 0)
        fputc(' ', f);
}

/* Takes the drawn status line off, leaving the cursor where it began. */
static void status_erase(void)
{
    if (!status_chars)
        return;
    fputc('\r', stderr);
    spaces(stderr, status_chars);
    fputc('\r', stderr);
    fflush(stderr);
}

static void status_draw(void)
{
    if (!status_text || !*status_text)
        return;
    fputc('\r', stderr);
    fputs(status_text, stderr);
    fflush(stderr);
}

/*
 * Around every line written to the terminal -- `Logger`'s and this file's:
 * `before` takes the status line off, `after` draws it again under
 * what was written, unless stdout was left in the middle of a line by `Write`,
 * where drawing would land on top of it. `whole_line` says the write ended
 * one, which is all `WriteLine` and `Logger` ever do.
 */
void bta_console_before(void)
{
    g_mutex_lock(&status_lock);
    if (status_chars) {
        fflush(stdout);
        status_erase();
    }
    g_mutex_unlock(&status_lock);
}

void bta_console_after(bool whole_line)
{
    g_mutex_lock(&status_lock);
    if (whole_line)
        out_midline = false;
    if (status_chars && !out_midline)
        status_draw();
    g_mutex_unlock(&status_lock);
}

/* ------------------------------------------------------------- the values */

/* `values` joined by a space, the way `Logger` joins them; NULL on a value
 * whose conversion threw, which is left pending. */
static char *joined(JSContext *ctx, int argc, JSValueConst *argv)
{
    GString *out = g_string_new(NULL);
    for (int i = 0; i < argc; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);
        if (!s) {
            g_string_free(out, TRUE);
            return NULL;
        }
        if (i)
            g_string_append_c(out, ' ');
        g_string_append(out, s);
        JS_FreeCString(ctx, s);
    }
    return g_string_free(out, FALSE);
}

/* Text from the outside world as a string: bytes that are not UTF-8 become
 * U+FFFD rather than whatever the engine would make of them. */
static JSValue text_value(JSContext *ctx, const char *bytes, gssize len)
{
    char   *valid = g_utf8_make_valid(bytes, len);
    JSValue v     = JS_NewString(ctx, valid);
    g_free(valid);
    return v;
}

/* ----------------------------------------------------------------- reading */

#ifdef G_OS_WIN32
/* One line from the console itself, in UTF-16, without its CR LF; NULL at the
 * end (Ctrl+Z) or on an error. */
static char *win_console_line(void)
{
    HANDLE  in = GetStdHandle(STD_INPUT_HANDLE);
    GString *line = g_string_new(NULL);
    wchar_t buf[256];
    bool    any = false;

    for (;;) {
        DWORD got = 0;
        if (!ReadConsoleW(in, buf, G_N_ELEMENTS(buf), &got, NULL) || got == 0)
            break;
        any = true;
        char *chunk = g_utf16_to_utf8((const gunichar2 *)buf, got, NULL, NULL, NULL);
        if (chunk) {
            g_string_append(line, chunk);
            g_free(chunk);
        }
        if (line->len && line->str[line->len - 1] == '\n')
            break;
    }
    /* Ctrl+Z at the start of a line is the console's end of input. */
    if (!any || (line->len && line->str[0] == 0x1a)) {
        g_string_free(line, TRUE);
        return NULL;
    }
    return g_string_free(line, FALSE);
}
#endif

/* **A pipe or a file on stdin is read as its bytes.** Windows' C library opens
 * it in text mode, which turns CR LF into LF and, worse, takes a 0x1A byte for
 * the end of the input: `ReadAll` lost whatever came after one. */
static void stdin_as_bytes(void)
{
#ifdef G_OS_WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
}

/* One line with its newline, as read; NULL at the end of the input. */
static char *read_raw_line(void)
{
#ifdef G_OS_WIN32
    if (stream_is_terminal(0))
        return win_console_line();
#endif
    stdin_as_bytes();
    GString *line = g_string_new(NULL);
    char     buf[4096];
    bool     any = false;

    while (fgets(buf, sizeof buf, stdin)) {
        any = true;
        g_string_append(line, buf);
        if (line->len && line->str[line->len - 1] == '\n')
            break;
    }
    if (!any) {
        g_string_free(line, TRUE);
        return NULL;
    }
    return g_string_free(line, FALSE);
}

static void chomp(char *s)
{
    size_t n = strlen(s);
    if (n && s[n - 1] == '\n')
        s[--n] = 0;
    if (n && s[n - 1] == '\r')
        s[--n] = 0;
}

static JSValue con_read_line(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    fflush(stdout);
    char *line = read_raw_line();
    if (!line)
        return JS_NULL;
    chomp(line);
    JSValue v = text_value(ctx, line, -1);
    g_free(line);
    return v;
}

static JSValue con_read_all(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    fflush(stdout);
    GString *all = g_string_new(NULL);
#ifdef G_OS_WIN32
    if (stream_is_terminal(0)) {
        char *line;
        while ((line = win_console_line())) {
            g_string_append(all, line);
            g_free(line);
        }
    } else
#endif
    {
        char   buf[65536];
        size_t got;

        stdin_as_bytes();
        while ((got = fread(buf, 1, sizeof buf, stdin)) > 0)
            g_string_append_len(all, buf, (gssize)got);
    }
    JSValue v = text_value(ctx, all->str, (gssize)all->len);
    g_string_free(all, TRUE);
    return v;
}

/* Echo off on a terminal's input, for one line; answers whether it was. */
static bool echo_off(void *saved)
{
#ifdef G_OS_WIN32
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD *mode = saved;
    if (!GetConsoleMode(in, mode))
        return false;
    return SetConsoleMode(in, *mode & ~ENABLE_ECHO_INPUT) != 0;
#else
    struct termios *t = saved, quiet;
    if (tcgetattr(0, t) != 0)
        return false;
    quiet = *t;
    quiet.c_lflag &= ~(tcflag_t)ECHO;
    return tcsetattr(0, TCSAFLUSH, &quiet) == 0;
#endif
}

static void echo_back(void *saved)
{
#ifdef G_OS_WIN32
    SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), *(DWORD *)saved);
#else
    tcsetattr(0, TCSAFLUSH, (struct termios *)saved);
#endif
}

static JSValue con_read_secret(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    (void)this_val;
    char *prompt = argc > 0 && !JS_IsUndefined(argv[0]) ? joined(ctx, 1, argv) : g_strdup("");
    if (!prompt)
        return JS_EXCEPTION;

    /* The prompt goes to stderr, as getpass(3) sends it to the terminal: the
     * program's output may be a pipe, and a prompt in it is noise. */
    bta_console_before();
    fflush(stdout);
    fputs(prompt, stderr);
    fflush(stderr);
    g_free(prompt);

#ifdef G_OS_WIN32
    DWORD saved;
#else
    struct termios saved;
#endif
    bool quiet = stream_is_terminal(0) && echo_off(&saved);
    char *line = read_raw_line();
    if (quiet) {
        echo_back(&saved);
        /* The Enter that ended it was not echoed either. */
        fputc('\n', stderr);
        fflush(stderr);
    }
    bta_console_after(false);

    if (!line)
        return JS_NULL;
    chomp(line);
    JSValue v = text_value(ctx, line, -1);
    /* A secret is not left lying in freed memory longer than it must be. */
    memset(line, 0, strlen(line));
    g_free(line);
    return v;
}

/* ----------------------------------------------------------------- writing */

static JSValue con_write(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    (void)this_val;
    char *text = joined(ctx, argc, argv);
    if (!text)
        return JS_EXCEPTION;
    if (*text) {
        bta_console_before();
        fputs(text, stdout);
        fflush(stdout);
        g_mutex_lock(&status_lock);
        out_midline = text[strlen(text) - 1] != '\n';
        g_mutex_unlock(&status_lock);
        bta_console_after(false);
    }
    g_free(text);
    return JS_UNDEFINED;
}

static JSValue con_write_line(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    (void)this_val;
    char *text = joined(ctx, argc, argv);
    if (!text)
        return JS_EXCEPTION;
    bta_console_before();
    fputs(text, stdout);
    fputc('\n', stdout);
    fflush(stdout);
    bta_console_after(true);
    g_free(text);
    return JS_UNDEFINED;
}

static JSValue con_error(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    (void)this_val;
    char *text = joined(ctx, argc, argv);
    if (!text)
        return JS_EXCEPTION;
    bta_console_before();
    fflush(stdout);
    fputs(text, stderr);
    fputc('\n', stderr);
    fflush(stderr);
    bta_console_after(false);
    g_free(text);
    return JS_UNDEFINED;
}

static JSValue con_status(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    (void)this_val;
    char *text = argc > 0 ? joined(ctx, argc, argv) : g_strdup("");
    if (!text)
        return JS_EXCEPTION;

    /* A status nobody can see is not drawn: a pipe or a file gets nothing,
     * which is what makes it safe to call on every step. */
    if (!stream_is_terminal(2)) {
        g_free(text);
        return JS_UNDEFINED;
    }
    /* One line: a newline in it would leave half of it behind. */
    for (char *p = text; *p; p++)
        if (*p == '\n' || *p == '\r' || *p == '\t')
            *p = ' ';

    /* Cut to one column less than the terminal, so the cursor never wraps. */
    int  width = terminal_width();
    long chars = g_utf8_strlen(text, -1);
    if (width > 1 && chars > width - 1) {
        *g_utf8_offset_to_pointer(text, width - 1) = 0;
        chars = width - 1;
    }

    g_mutex_lock(&status_lock);
    fflush(stdout);
    status_erase();
    if (chars) {
        fputs(text, stderr);
        fflush(stderr);
    }
    g_free(status_text);
    status_text  = chars ? text : NULL;
    status_chars = chars;
    g_mutex_unlock(&status_lock);
    if (!chars)
        g_free(text);
    return JS_UNDEFINED;
}

/* --------------------------------------------------------------- styling */

static const struct { const char *name; int code; } con_styles[] = {
    { "bold", 1 }, { "dim", 2 }, { "italic", 3 }, { "underline", 4 },
    { "black", 30 }, { "red", 31 }, { "green", 32 }, { "yellow", 33 },
    { "blue", 34 }, { "magenta", 35 }, { "cyan", 36 }, { "white", 37 },
};

static JSValue con_style(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "Console.Style(text, style): the style is missing, "
                                      "such as \"bold red\"");
    const char *text  = JS_ToCString(ctx, argv[0]);
    if (!text)
        return JS_EXCEPTION;
    const char *style = JS_ToCString(ctx, argv[1]);
    if (!style) {
        JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }

    /* Every word is checked even when nothing will be drawn: a misspelt
     * colour should be found on the developer's terminal, not on the first
     * one that happens to have colour. */
    GString *codes = g_string_new(NULL);
    char   **words = g_strsplit_set(style, " ,", -1);
    JSValue  out   = JS_UNDEFINED;

    for (char **w = words; *w; w++) {
        if (!**w)
            continue;
        int code = 0;
        for (size_t i = 0; i < G_N_ELEMENTS(con_styles); i++)
            if (!g_ascii_strcasecmp(*w, con_styles[i].name))
                code = con_styles[i].code;
        if (!code) {
            out = JS_ThrowRangeError(ctx, "Console.Style: '%s' is not a style -- bold, dim, "
                                          "italic, underline, or black, red, green, yellow, "
                                          "blue, magenta, cyan, white", *w);
            break;
        }
        g_string_append_printf(codes, "%s%d", codes->len ? ";" : "", code);
    }

    if (JS_IsUndefined(out)) {
        if (codes->len && colors_on()) {
            char *s = g_strdup_printf("\x1b[%sm%s\x1b[0m", codes->str, text);
            out = JS_NewString(ctx, s);
            g_free(s);
        } else {
            out = JS_NewString(ctx, text);
        }
    }
    g_strfreev(words);
    g_string_free(codes, TRUE);
    JS_FreeCString(ctx, text);
    JS_FreeCString(ctx, style);
    return out;
}

/* ------------------------------------------------------------- the facts */

static JSValue con_get_out_tty(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return JS_NewBool(ctx, stream_is_terminal(1));
}

static JSValue con_get_in_tty(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return JS_NewBool(ctx, stream_is_terminal(0));
}

static JSValue con_get_err_tty(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return JS_NewBool(ctx, stream_is_terminal(2));
}

static JSValue con_get_width(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return JS_NewInt32(ctx, terminal_width());
}

static JSValue con_get_colors(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return JS_NewBool(ctx, colors_on());
}

static const JSCFunctionListEntry con_props[] = {
    /* WriteLine(...values)
     *   the values, joined by a space, as **one line of the program's output**
     *   on stdout -- the answer it was run for. A `Status` line is taken off
     *   and drawn again under it. What `print` was, before there was a
     *   `Console` to put it in
     */
    JS_CFUNC_DEF("WriteLine", 1, con_write_line),
    /* Write(...values)
     *   the values, joined by a space, to stdout **with no newline**: a prompt
     *   before `ReadLine`, or a line built in pieces. `WriteLine` is the whole
     *   line
     */
    JS_CFUNC_DEF("Write", 1, con_write),
    /* Error(...values)
     *   one line to stderr, **with no level and no prefix**: the usage of a
     *   command, *no such file*. What a person reads when the program could
     *   not do what was asked -- `Logger.Error` is the diagnosis, with a
     *   level and a target that may be a journal
     */
    JS_CFUNC_DEF("Error", 1, con_error),
    /* ReadLine() -> string
     *   the next line of stdin, without its line ending, or `null` when the
     *   input is over. **It waits**: right for a tool with a `main`, a frozen
     *   window anywhere else. Text that is not UTF-8 arrives with U+FFFD in it
     */
    JS_CFUNC_DEF("ReadLine", 0, con_read_line),
    /* ReadAll() -> string
     *   everything stdin will ever send, as text -- what a filter reads
     *   (`cat data.csv | bintana tool`). On a terminal it waits for the end of
     *   the input: Ctrl+D, or Ctrl+Z and Enter on Windows
     */
    JS_CFUNC_DEF("ReadAll", 0, con_read_all),
    /* ReadSecret([prompt]) -> string
     *   a line typed **without being shown**: `prompt` goes to stderr, the
     *   terminal's echo is off until Enter, and the answer is the line, or
     *   `null` when the input is over. From a pipe it is an ordinary line, so
     *   a script can still answer it
     */
    JS_CFUNC_DEF("ReadSecret", 1, con_read_secret),
    /* Status([...values])
     *   one line on stderr that is **rewritten in place** -- progress, a
     *   count -- cut to the terminal's width; `Status()` takes it away. Drawn
     *   only while stderr is a terminal, so a pipe or a file gets nothing, and
     *   kept under whatever `WriteLine`, `Write` or `Logger` writes meanwhile
     */
    JS_CFUNC_DEF("Status", 1, con_status),
    /* Style(text, style) -> string
     *   `text` with `style` -- words among `bold` `dim` `italic` `underline`
     *   and `black` `red` `green` `yellow` `blue` `magenta` `cyan` `white`,
     *   as `"bold red"` -- when `Colors` is true, and `text` as it was when
     *   not. A word it does not know is refused either way
     */
    JS_CFUNC_DEF("Style", 2, con_style),
    /* OutputIsTerminal -> boolean
     *   whether stdout is a terminal: a person reading, rather than a pipe or
     *   a file. What decides whether output can be decorated
     */
    JS_CGETSET_DEF("OutputIsTerminal", con_get_out_tty, NULL),
    /* InputIsTerminal -> boolean
     *   whether stdin is a terminal -- somebody to ask -- rather than a pipe
     *   or a file to read
     */
    JS_CGETSET_DEF("InputIsTerminal", con_get_in_tty, NULL),
    /* ErrorIsTerminal -> boolean
     *   whether stderr is a terminal, which is where `Status` draws
     */
    JS_CGETSET_DEF("ErrorIsTerminal", con_get_err_tty, NULL),
    /* Width -> number
     *   the terminal's columns, asked each time (a window can be resized), or
     *   `0` when no stream is a terminal
     */
    JS_CGETSET_DEF("Width", con_get_width, NULL),
    /* Colors -> boolean
     *   whether `Style` draws: stdout and stderr are both terminals, `NO_COLOR`
     *   is not set and the terminal is not `dumb`. Both, so that a style never
     *   lands in a file whichever stream a styled line is written to
     */
    JS_CGETSET_DEF("Colors", con_get_colors, NULL),
};

void bta_console_init(JSContext *ctx, JSValue global)
{
    JSValue console = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, console, con_props, G_N_ELEMENTS(con_props));
    JS_SetPropertyStr(ctx, global, "Console", console);
}

/*
 * A `Task`'s thread: the writing half and the facts. No `Read*` -- stdin is
 * the main thread's, and two threads reading it split one line between them
 * -- and no `Status`, which is the program's one progress line and belongs to
 * whoever is waiting on the work: a worker `Report`s, and the window or the
 * `main` draws.
 */
void bta_console_init_worker(JSContext *ctx, JSValue global)
{
    static const char *const keep[] = {
        "WriteLine", "Write", "Error", "Style",
        "OutputIsTerminal", "InputIsTerminal", "ErrorIsTerminal", "Width", "Colors",
    };
    JSValue console = JS_NewObject(ctx);

    for (size_t i = 0; i < G_N_ELEMENTS(con_props); i++)
        for (size_t k = 0; k < G_N_ELEMENTS(keep); k++)
            if (!strcmp(con_props[i].name, keep[k]))
                JS_SetPropertyFunctionList(ctx, console, &con_props[i], 1);
    JS_SetPropertyStr(ctx, global, "Console", console);
}

void bta_console_cleanup(void)
{
    /* A status line left at exit is taken off, so the shell's prompt does not
     * come back after a half-erased "37 of 40". */
    g_mutex_lock(&status_lock);
    if (status_chars) {
        status_erase();
        status_chars = 0;
    }
    g_clear_pointer(&status_text, g_free);
    g_mutex_unlock(&status_lock);
}
