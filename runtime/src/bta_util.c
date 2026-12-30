/*
 * The small shared helpers every part of the runtime needs, in a file that every
 * host links: two number conversions, and the line/column model `Text` and the
 * editor both answer with.
 *
 * They used to live in `bta_widget.c`, which was the file with the most numeric
 * setters and not the file they belong to: `bta_network.c` and `bta_xml.c` use
 * both, and so does the console host, which links neither widget file. Keeping
 * them here is what lets `bintana` and `bintana-gui` share one definition
 * instead of two copies that can drift apart.
 */
#include "bta.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

/*
 * The operating system this build targets, in the one spelling the
 * source-file suffix and `Environment.Platform` share: `linux`, `windows`,
 * `macos`. Empty for a target none of those names, so no platform-suffixed
 * file is selected there and only the common ones load.
 *
 * It is a fact of the build and not of the machine's `uname`: `Environment.OS`
 * answers that one (and says `Darwin` on macOS), while this is what the
 * loader compares a `Foo.<platform>.js` suffix against.
 */
const char *bta_platform(void)
{
#if defined(G_OS_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return "";
#endif
}

/*
 * A number, or a refusal that names what arrived.
 *
 * `JS_ToInt32` is why `Margin = "0 0 0 12"` was a silent zero. ToNumber on a
 * string that is not a number answers NaN, ToInt32(NaN) is 0, and nothing along
 * that road fails -- so every numeric property in this runtime took whatever it
 * was handed, and a gap that never appeared was the only symptom. Found in a
 * delivered application whose month label asked for a margin the way `Padding`
 * is written, four sizes in a string.
 *
 * Every other setter here refuses what it cannot use and says what the value
 * was. This is that, once, for all of them -- the alternative being the same
 * check written twenty-eight times, which is twenty-eight chances to leave one
 * out.
 *
 * `""` and `null` are 0 and not a refusal: that is what ToNumber says they are,
 * and a property grid clearing a field means nothing-was-asked-for. What is
 * refused is a value with no numeric reading at all.
 */
/* How many bytes the line separator starting at `p` takes, or 0 when there is
 * none.  These are the ones GTK breaks on, measured: `\n`, `\r\n` as one, a
 * lone `\r` and U+2029.  U+2028 does **not** break a buffer, although Pango
 * breaks it when it lays a paragraph out -- which is why `Text.Lines` and
 * `LineOf` can disagree on that one character, and why this one is the
 * editor's model: the line a `GotoLine` lands on is GTK's. */
static int line_break_len(const char *p)
{
    if (*p == '\n')
        return 1;
    if (*p == '\r')
        return p[1] == '\n' ? 2 : 1;
    if (g_utf8_get_char(p) == 0x2029)
        return (int)(g_utf8_next_char(p) - p);
    return 0;
}

/*
 * The line (1-based) a **JavaScript string index** falls on.
 *
 * **An index counts UTF-16 units and GTK counts characters, so the conversion
 * is not the identity.**  In `"🙂\nx"` the index 2 is the `\n` -- line 1 --
 * while the second *character* is the `x` -- line 2.  Asking GTK for
 * `get_iter_at_offset(2)` would answer line 2 and look right on every file
 * without astral characters, which is the shape of bug this walks to avoid.
 *
 * The walk advances while the character's whole width fits before the index,
 * which leaves an index inside a surrogate pair on the line of the character
 * holding it, and an index inside a `\r\n` on the line that break ends.
 * Clamped: below the start is line 1 and past the end is the last line.
 *
 * Shared with `Text.LineOf`, which runs it over the string it is handed --
 * one model, so the editor and a file scanner cannot answer differently.
 */
int bta_line_of_utf16(const char *s, int index)
{
    const char *p     = s;
    int         units = 0;
    int         line  = 1;

    while (*p) {
        int br = line_break_len(p);
        int n  = br ? br : (int)(g_utf8_next_char(p) - p);
        int u  = br == 2 ? 2 : (g_utf8_get_char(p) > 0xFFFF ? 2 : 1);

        /* The index falls inside this character, or before it: stop. */
        if (units + u > index)
            break;

        units += u;
        p     += n;
        if (br)
            line++;
    }
    return line;
}

/*
 * The character offset of a line/column, 1-based, clamped the way `GotoLine`
 * and `Select` clamp: a line past the last one answers as the last one, and a
 * column past the end of the line answers as the end of the line.
 *
 * `Text.OffsetAt` is this.  The editor does not use it: it has
 * `gtk_text_iter_set_line_offset`, and `Select` already clamps by the same
 * rule -- which the suite asserts rather than assumes.
 */
int bta_chars_at_position(const char *s, int line, int column)
{
    const char *p     = s;
    int         chars = 0;
    int         l     = 1;

    if (line < 1)   line   = 1;
    if (column < 1) column = 1;

    for (;;) {
        const char *end = p;
        int         len = 0;

        while (*end && !line_break_len(end)) {
            end = g_utf8_next_char(end);
            len++;
        }

        /* The text's last line answers for a line asked for beyond it. */
        if (l == line || !*end) {
            int take = column - 1;
            return chars + (take > len ? len : take);
        }

        int br = line_break_len(end);
        chars += len + (br == 2 ? 2 : 1);
        p      = end + br;
        l++;
    }
}

/* Whether an object has a text of its own: a `toString` that is not the one every
 * object is born with, whose "[object Object]" is nobody's text. */
static bool has_text(JSContext *ctx, JSValueConst val)
{
    JSValue plain = JS_NewObject(ctx);
    JSValue its   = JS_GetPropertyStr(ctx, val, "toString");
    JSValue born  = JS_GetPropertyStr(ctx, plain, "toString");
    bool    own   = JS_IsFunction(ctx, its) && !JS_IsStrictEqual(ctx, its, born);

    if (JS_IsException(its))
        JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, its);
    JS_FreeValue(ctx, born);
    JS_FreeValue(ctx, plain);
    return own;
}

const char *bta_to_text_len(JSContext *ctx, size_t *len, JSValueConst val,
                            const char *name)
{
    if (JS_IsNull(val)) {
        JSValue     none = JS_NewString(ctx, "");
        const char *s    = JS_ToCStringLen(ctx, len, none);

        JS_FreeValue(ctx, none);
        return s;
    }

    const char *what = JS_IsUndefined(val)        ? "undefined"
                     : !JS_IsObject(val)          ? NULL
                     : JS_IsArray(val)            ? "a list"
                     : JS_IsFunction(ctx, val)    ? "a function"
                     : !has_text(ctx, val)        ? "an object" : NULL;
    if (what) {
        JS_ThrowTypeError(ctx, "%s: %s is not a text", name, what);
        return NULL;
    }
    return JS_ToCStringLen(ctx, len, val);
}

const char *bta_to_text(JSContext *ctx, JSValueConst val, const char *name)
{
    return bta_to_text_len(ctx, NULL, val, name);
}

bool bta_to_number(JSContext *ctx, JSValueConst val, const char *name, double *out)
{
    double n;

    if (JS_ToFloat64(ctx, &n, val))
        return false;                      /* it threw on the way; that stands */
    if (isnan(n)) {
        const char *had = JS_ToCString(ctx, val);

        JS_ThrowTypeError(ctx, "%s: %s%s%s is not a number", name,
                          JS_IsString(val) ? "\"" : "", had ? had : "?",
                          JS_IsString(val) ? "\"" : "");
        if (had)
            JS_FreeCString(ctx, had);
        return false;
    }
    *out = n;
    return true;
}

bool bta_to_int(JSContext *ctx, JSValueConst val, const char *name, int32_t *out)
{
    double n;

    if (!bta_to_number(ctx, val, name, &n))
        return false;

    /* A cast past what an `int32_t` holds is undefined in C and answers
     * differently per machine -- 1e12 came out INT32_MIN on this one -- which
     * is exactly the "accepted and quietly wrong" the helper exists to stop.
     * Infinity lands here too: `bta_to_number` refuses NaN and not it. */
    if (n < (double)INT32_MIN || n > (double)INT32_MAX) {
        char buf[G_ASCII_DTOSTR_BUF_SIZE];

        JS_ThrowRangeError(ctx, "%s: %s is outside the range of an integer",
                           name, g_ascii_formatd(buf, sizeof buf, "%g", n));
        return false;
    }

    /* Truncated the way ToInt32 truncates, so a value that was already legal
     * stays legal: 8.7 is 8 here as it was before. */
    *out = (int32_t)n;
    return true;
}

bool bta_to_amount(JSContext *ctx, JSValueConst val, const char *name, double *out)
{
    if (JS_IsNull(val) || JS_IsBool(val)) {
        JS_ThrowTypeError(ctx, "%s: %s is not a number", name,
                          JS_IsNull(val) ? "null" : JS_ToBool(ctx, val) ? "true" : "false");
        return false;
    }
    if (JS_IsString(val)) {
        const char *text = JS_ToCString(ctx, val);

        if (!text)
            return false;

        bool blank = text[strspn(text, " \t\r\n")] == '\0';

        JS_FreeCString(ctx, text);
        if (blank) {
            JS_ThrowTypeError(ctx, "%s: an empty text is not a number", name);
            return false;
        }
    }

    double n;

    if (!bta_to_number(ctx, val, name, &n))
        return false;
    if (!isfinite(n)) {
        JS_ThrowRangeError(ctx, "%s: %sInfinity is not a number to work with",
                           name, n < 0 ? "-" : "");
        return false;
    }
    *out = n;
    return true;
}

bool bta_to_whole(JSContext *ctx, JSValueConst val, const char *name, int32_t *out)
{
    double n;

    if (!bta_to_amount(ctx, val, name, &n))
        return false;
    if (n != floor(n)) {
        const char *had = JS_ToCString(ctx, val);

        JS_ThrowRangeError(ctx, "%s: %s is not a whole number", name, had ? had : "?");
        if (had)
            JS_FreeCString(ctx, had);
        return false;
    }
    return bta_to_int(ctx, val, name, out);
}

/*
 * A `GError` said in words of ours.
 *
 * **GLib's own sentence is translated**, so an error a program catches says
 * "No existe el fichero o el directorio" on a Spanish desktop and "No such file
 * or directory" on an English one: it reads differently on each machine, cannot
 * be matched by a program, and does not paste into a report.  The domain and
 * the code do not move, so they are what a sentence is built from -- the pairs
 * below are the ones the runtime's own verbs meet.
 *
 * `NULL` -- no error at all, which the call sites used to answer by hand -- is
 * "unknown error".  A pair that is not in the table is named by its domain and
 * its code, which is still stable and still quotable.  That fallback lives in
 * one buffer per thread -- a `Task` worker can reach `File` too -- and every use
 * formats it into the sentence it belongs to before anything else runs.
 */
const char *bta_gerror_text(const GError *err)
{
    static _Thread_local char other[80];

    if (!err)
        return "unknown error";

    if (err->domain == G_FILE_ERROR) {
        switch ((GFileError)err->code) {
        case G_FILE_ERROR_EXIST:       return "it is already there";
        case G_FILE_ERROR_ISDIR:       return "it is a directory";
        case G_FILE_ERROR_ACCES:       return "permission denied";
        case G_FILE_ERROR_NAMETOOLONG: return "the name is too long";
        case G_FILE_ERROR_NOENT:       return "no such file or directory";
        case G_FILE_ERROR_NOTDIR:      return "a directory in the path is not one";
        case G_FILE_ERROR_NXIO:        return "the device is not there";
        case G_FILE_ERROR_NODEV:       return "it is not a device";
        case G_FILE_ERROR_ROFS:        return "the filesystem is read-only";
        case G_FILE_ERROR_TXTBSY:      return "it is in use as text";
        case G_FILE_ERROR_FAULT:       return "the address is not valid";
        case G_FILE_ERROR_LOOP:        return "too many symbolic links";
        case G_FILE_ERROR_NOSPC:       return "no space left";
        case G_FILE_ERROR_NOMEM:       return "there is not enough memory";
        case G_FILE_ERROR_MFILE:       return "the process holds too many files";
        case G_FILE_ERROR_NFILE:       return "too many open files";
        case G_FILE_ERROR_BADF:        return "the descriptor is not valid";
        case G_FILE_ERROR_INVAL:       return "invalid argument";
        case G_FILE_ERROR_PIPE:        return "the pipe is broken";
        case G_FILE_ERROR_AGAIN:       return "it would have waited";
        case G_FILE_ERROR_INTR:        return "the call was interrupted";
        case G_FILE_ERROR_IO:          return "the device failed";
        case G_FILE_ERROR_PERM:        return "permission denied";
        case G_FILE_ERROR_NOSYS:       return "it is not implemented";
        case G_FILE_ERROR_FAILED:      return "it failed";
        default: break;
        }
    } else if (err->domain == G_IO_ERROR) {
        switch ((GIOErrorEnum)err->code) {
        case G_IO_ERROR_FAILED:              return "it failed";
        case G_IO_ERROR_NOT_FOUND:           return "no such file or directory";
        case G_IO_ERROR_EXISTS:              return "it is already there";
        case G_IO_ERROR_IS_DIRECTORY:        return "it is a directory";
        case G_IO_ERROR_NOT_DIRECTORY:       return "it is not a directory";
        case G_IO_ERROR_NOT_EMPTY:           return "it is not empty";
        case G_IO_ERROR_NOT_REGULAR_FILE:    return "it is not a regular file";
        case G_IO_ERROR_NOT_SYMBOLIC_LINK:   return "it is not a symbolic link";
        case G_IO_ERROR_NOT_MOUNTABLE_FILE:  return "it cannot be mounted";
        case G_IO_ERROR_FILENAME_TOO_LONG:   return "the name is too long";
        case G_IO_ERROR_INVALID_FILENAME:    return "the name is not valid";
        case G_IO_ERROR_TOO_MANY_LINKS:      return "too many symbolic links";
        case G_IO_ERROR_NO_SPACE:            return "no space left";
        case G_IO_ERROR_INVALID_ARGUMENT:    return "invalid argument";
        case G_IO_ERROR_PERMISSION_DENIED:   return "permission denied";
        case G_IO_ERROR_NOT_SUPPORTED:       return "it is not supported here";
        case G_IO_ERROR_NOT_MOUNTED:         return "it is not mounted";
        case G_IO_ERROR_ALREADY_MOUNTED:     return "it is already mounted";
        case G_IO_ERROR_CLOSED:              return "it is closed";
        case G_IO_ERROR_CANCELLED:           return "the operation was cancelled";
        case G_IO_ERROR_PENDING:             return "another operation is still pending";
        case G_IO_ERROR_READ_ONLY:           return "it is read-only";
        case G_IO_ERROR_CANT_CREATE_BACKUP:  return "the backup could not be made";
        case G_IO_ERROR_WRONG_ETAG:          return "it changed while it was read";
        case G_IO_ERROR_TIMED_OUT:           return "it took too long";
        case G_IO_ERROR_WOULD_RECURSE:       return "it would recurse";
        case G_IO_ERROR_BUSY:                return "it is busy";
        case G_IO_ERROR_WOULD_BLOCK:         return "it would have waited";
        case G_IO_ERROR_HOST_NOT_FOUND:      return "the host was not found";
        case G_IO_ERROR_WOULD_MERGE:         return "it would merge";
        case G_IO_ERROR_TOO_MANY_OPEN_FILES: return "too many open files";
        case G_IO_ERROR_NOT_INITIALIZED:     return "it was not started";
        case G_IO_ERROR_ADDRESS_IN_USE:      return "the address is already in use";
        case G_IO_ERROR_PARTIAL_INPUT:       return "the input ended in the middle";
        case G_IO_ERROR_INVALID_DATA:        return "the data is not what it claims";
        case G_IO_ERROR_DBUS_ERROR:          return "the other service failed";
        case G_IO_ERROR_HOST_UNREACHABLE:    return "the host is unreachable";
        case G_IO_ERROR_NETWORK_UNREACHABLE: return "the network is unreachable";
        case G_IO_ERROR_CONNECTION_REFUSED:  return "the connection was refused";
        case G_IO_ERROR_CONNECTION_CLOSED:   return "the other side closed the connection";
        case G_IO_ERROR_PROXY_FAILED:        return "the proxy failed";
        case G_IO_ERROR_PROXY_AUTH_FAILED:   return "the proxy refused the credentials";
        case G_IO_ERROR_PROXY_NEED_AUTH:     return "the proxy wants credentials";
        case G_IO_ERROR_PROXY_NOT_ALLOWED:   return "the proxy is not allowed";
        case G_IO_ERROR_MESSAGE_TOO_LARGE:   return "the message is too large";
        case G_IO_ERROR_NO_SUCH_DEVICE:      return "the device is not there";
        case G_IO_ERROR_DESTINATION_UNSET:   return "the destination was not set";
        default: break;
        }
    } else if (err->domain == G_SPAWN_ERROR) {
        switch ((GSpawnError)err->code) {
        case G_SPAWN_ERROR_FORK:        return "the fork failed";
        case G_SPAWN_ERROR_READ:        return "the pipe could not be read";
        case G_SPAWN_ERROR_CHDIR:       return "the working directory cannot be entered";
        case G_SPAWN_ERROR_ACCES:       return "permission denied";
        case G_SPAWN_ERROR_PERM:        return "permission denied";
        case G_SPAWN_ERROR_TOO_BIG:     return "the arguments do not fit";
        case G_SPAWN_ERROR_NOEXEC:      return "it is not executable";
        case G_SPAWN_ERROR_NAMETOOLONG: return "the name is too long";
        case G_SPAWN_ERROR_NOENT:       return "no such file or directory";
        case G_SPAWN_ERROR_NOMEM:       return "there is not enough memory";
        case G_SPAWN_ERROR_NOTDIR:      return "a directory in the path is not one";
        case G_SPAWN_ERROR_LOOP:        return "too many symbolic links";
        case G_SPAWN_ERROR_TXTBUSY:     return "it is in use as text";
        case G_SPAWN_ERROR_IO:          return "the device failed";
        case G_SPAWN_ERROR_NFILE:       return "too many open files";
        case G_SPAWN_ERROR_MFILE:       return "the process holds too many files";
        case G_SPAWN_ERROR_INVAL:       return "invalid argument";
        case G_SPAWN_ERROR_ISDIR:       return "it is a directory";
        case G_SPAWN_ERROR_LIBBAD:      return "a library it needs is damaged";
        case G_SPAWN_ERROR_FAILED:      return "it could not be started";
        default: break;
        }
    } else if (err->domain == G_CONVERT_ERROR) {
        switch ((GConvertError)err->code) {
        case G_CONVERT_ERROR_NO_CONVERSION:     return "there is no such conversion";
        case G_CONVERT_ERROR_ILLEGAL_SEQUENCE:  return "the text is not valid for it";
        case G_CONVERT_ERROR_FAILED:            return "the conversion failed";
        case G_CONVERT_ERROR_PARTIAL_INPUT:     return "the input ended in the middle";
        case G_CONVERT_ERROR_BAD_URI:           return "the URI is not usable";
        case G_CONVERT_ERROR_NOT_ABSOLUTE_PATH: return "the path is not absolute";
        case G_CONVERT_ERROR_NO_MEMORY:         return "there is not enough memory";
        case G_CONVERT_ERROR_EMBEDDED_NUL:      return "the text has a NUL in it";
        default: break;
        }
    } else if (err->domain == G_TLS_ERROR) {
        switch ((GTlsError)err->code) {
        case G_TLS_ERROR_UNAVAILABLE:              return "TLS is not available";
        case G_TLS_ERROR_MISC:                     return "TLS failed";
        case G_TLS_ERROR_BAD_CERTIFICATE:          return "the certificate is not valid";
        case G_TLS_ERROR_NOT_TLS:                  return "the other side does not speak TLS";
        case G_TLS_ERROR_HANDSHAKE:                return "the handshake failed";
        case G_TLS_ERROR_CERTIFICATE_REQUIRED:     return "a certificate is required";
        case G_TLS_ERROR_EOF:                      return "the other side closed without saying goodbye";
        case G_TLS_ERROR_INAPPROPRIATE_FALLBACK:   return "the fallback was refused";
        case G_TLS_ERROR_BAD_CERTIFICATE_PASSWORD: return "the certificate's password is wrong";
        default: break;
        }
    } else if (err->domain == G_KEY_FILE_ERROR) {
        switch ((GKeyFileError)err->code) {
        case G_KEY_FILE_ERROR_UNKNOWN_ENCODING: return "it is not valid UTF-8";
        case G_KEY_FILE_ERROR_PARSE:            return "it is not a settings file";
        case G_KEY_FILE_ERROR_NOT_FOUND:        return "it was not found";
        case G_KEY_FILE_ERROR_KEY_NOT_FOUND:    return "there is no such key";
        case G_KEY_FILE_ERROR_GROUP_NOT_FOUND:  return "there is no such group";
        case G_KEY_FILE_ERROR_INVALID_VALUE:    return "the value is not valid";
        default: break;
        }
    } else if (err->domain == G_MARKUP_ERROR) {
        switch ((GMarkupError)err->code) {
        case G_MARKUP_ERROR_BAD_UTF8:          return "it is not valid UTF-8";
        case G_MARKUP_ERROR_EMPTY:             return "it is empty";
        case G_MARKUP_ERROR_PARSE:             return "it is not markup";
        case G_MARKUP_ERROR_UNKNOWN_ELEMENT:   return "it names an element that does not exist";
        case G_MARKUP_ERROR_UNKNOWN_ATTRIBUTE: return "it names an attribute that does not exist";
        case G_MARKUP_ERROR_INVALID_CONTENT:   return "an element holds what it cannot";
        case G_MARKUP_ERROR_MISSING_ATTRIBUTE: return "an element is missing an attribute it needs";
        default: break;
        }
    } else if (err->domain == G_RESOLVER_ERROR) {
        switch ((GResolverError)err->code) {
        case G_RESOLVER_ERROR_NOT_FOUND:         return "the host was not found";
        case G_RESOLVER_ERROR_TEMPORARY_FAILURE: return "the host could not be looked up now";
        case G_RESOLVER_ERROR_INTERNAL:          return "the lookup failed";
        default: break;
        }
    } else if (err->domain == G_REGEX_ERROR) {
        /* The match and the replacement have codes of their own; every
         * other code is one way a pattern fails to compile. */
        switch (err->code) {
        case G_REGEX_ERROR_REPLACE: return "the replacement is not valid";
        case G_REGEX_ERROR_MATCH:   return "the match failed";
        case G_REGEX_ERROR_INTERNAL: return "the pattern engine failed";
        default:                    return "the pattern is not a valid regular expression";
        }
#if !defined(BTA_HEADLESS) && !defined(BTA_META_ONLY)
    } else if (err->domain == GDK_TEXTURE_ERROR) {
        switch ((GdkTextureError)err->code) {
        case GDK_TEXTURE_ERROR_TOO_LARGE:           return "the image is too large";
        case GDK_TEXTURE_ERROR_CORRUPT_IMAGE:       return "the image is damaged";
        case GDK_TEXTURE_ERROR_UNSUPPORTED_CONTENT: return "the image holds what cannot be shown";
        case GDK_TEXTURE_ERROR_UNSUPPORTED_FORMAT:  return "the image format is not supported";
        default: break;
        }
#endif
    } else if (!strcmp(g_quark_to_string(err->domain), "soup-session-error-quark")) {
        /* Named, not included: this file builds without libsoup. The codes
         * are SoupSessionError's, in its order. */
        switch (err->code) {
        case 0: return "the response could not be parsed";
        case 1: return "the response's encoding is not understood";
        case 2: return "there were too many redirects";
        case 3: return "the request was restarted too many times";
        case 4: return "a redirect named no location";
        case 5: return "a redirect named an address that is not valid";
        case 6: return "the request is already being sent";
        default: break;
        }
    }

    g_snprintf(other, sizeof other, "%s %d", g_quark_to_string(err->domain),
               err->code);
    return other;
}

/*
 * And the same for `errno`, because `g_strerror` is the C library's and it is
 * translated on each desktop too.  The numbers do not move, and these phrases
 * are word for word the ones the table above uses for the same conditions --
 * one wording whether a failure arrived as a `GError` or as a failed call.
 * An errno nobody here knows is `"errno N"`: still stable, still quotable.
 */
const char *bta_errno_text(int errnum)
{
    static _Thread_local char other[32];

    switch (errnum) {
    case EPERM:        return "permission denied";
    case ENOENT:       return "no such file or directory";
    case EINTR:        return "the call was interrupted";
    case EIO:          return "the device failed";
    case ENXIO:        return "the device is not there";
    case E2BIG:        return "the arguments do not fit";
    case ENOEXEC:      return "it is not executable";
    case EBADF:        return "the descriptor is not valid";
    case EAGAIN:       return "it would have waited";
    case ENOMEM:       return "there is not enough memory";
    case EACCES:       return "permission denied";
    case EFAULT:       return "the address is not valid";
    case EBUSY:        return "it is busy";
    case EEXIST:       return "it is already there";
    case EXDEV:        return "it would cross filesystems";
    case ENODEV:       return "it is not a device";
    case ENOTDIR:      return "a directory in the path is not one";
    case EISDIR:       return "it is a directory";
    case EINVAL:       return "invalid argument";
    case ENFILE:       return "too many open files";
    case EMFILE:       return "the process holds too many files";
    case EFBIG:        return "the file is too large";
    case ENOSPC:       return "no space left";
    case ESPIPE:       return "it cannot seek";
    case EROFS:        return "the filesystem is read-only";
    case EMLINK:       return "too many links";
    case EPIPE:        return "the pipe is broken";
    case ENAMETOOLONG: return "the name is too long";
    case ENOSYS:       return "it is not implemented";
    case ENOTEMPTY:    return "it is not empty";
    case ELOOP:        return "too many symbolic links";
    case ETXTBSY:      return "it is in use as text";
#ifdef ENOTSUP
    case ENOTSUP:      return "it is not supported here";
#endif
    case EADDRINUSE:   return "the address is already in use";
    case ENETUNREACH:  return "the network is unreachable";
    case ECONNREFUSED: return "the connection was refused";
    default: break;
    }

    g_snprintf(other, sizeof other, "errno %d", errnum);
    return other;
}

/*
 * Throws an Error whose message is a sentence of any length.
 *
 * QuickJS's `JS_Throw*Error` formats into 256 bytes and cuts the rest without a
 * word: a refusal listing two `pkcs11:` URIs lost the second one, and a message
 * quoting a long path loses its end.
 *
 * **Here and not in `bta_sys.c`, where it started**, because this is the file
 * every target links: `bintana-meta` takes `bta_form.c` on Windows (MinGW keeps
 * the widget bodies the metadata rows name) and needs this symbol, which a
 * toolkit-free metadata link has no other reason to carry.
 */
JSValue bta_throw_text(JSContext *ctx, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *text = g_strdup_vprintf(fmt, ap);
    va_end(ap);

    JSValue err = JS_NewError(ctx);
    if (JS_IsException(err)) {
        g_free(text);
        return JS_EXCEPTION;
    }
    JS_DefinePropertyValueStr(ctx, err, "message", JS_NewString(ctx, text),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    g_free(text);
    return JS_Throw(ctx, err);
}

/*
 * `Text.LineOf(text, index)`: the line a JavaScript string index falls on,
 * over `bta_line_of_utf16`. Here and not in bta_paint.c because the core
 * answers it for `check` without the drawing module, and the core's copy and
 * the graphical one both read the index with a bare `JS_ToInt32` -- so
 * `LineOf(src, "abc")` answered line 1. The index goes through `bta_to_int`
 * now, which refuses what is not a number.
 */
JSValue bta_text_line_of(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "Text.LineOf(text, index) needs the text "
                                      "and an index");

    int32_t index = 0;
    if (!bta_to_int(ctx, argv[1], "Text.LineOf", &index))
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s)
        return JS_EXCEPTION;

    int line = bta_line_of_utf16(s, index);
    JS_FreeCString(ctx, s);
    return JS_NewInt32(ctx, line);
}

/* ------------------------------------------------------- files and jobs */

/*
 * UTF-16/32 to UTF-8, with the byte order the BOM named.
 *
 * The code units are assembled by hand instead of casting the buffer: a BOM
 * says how the bytes are ordered, while `gunichar2` and `gunichar` are in the
 * host's order, and a file written on Windows may be read on either.  A length
 * that is not a whole number of units is not decoded here; the caller falls
 * back to the bytes, which is what a text parser can complain about.
 */
static char *text_from_utf16(const guint8 *data, gsize len, bool little,
                             gsize *out_len)
{
    if (len % 2 != 0)
        return NULL;

    gsize      units = len / 2;
    gunichar2 *u     = g_new(gunichar2, units > 0 ? units : 1);

    for (gsize i = 0; i < units; i++) {
        guint8 a = data[2 * i], b = data[2 * i + 1];

        u[i] = (gunichar2)(little ? (a | (b << 8)) : ((a << 8) | b));
    }

    glong    written = 0;
    GError  *error   = NULL;
    char    *out     = g_utf16_to_utf8(u, (glong)units, NULL, &written, &error);

    g_free(u);
    g_clear_error(&error);

    if (!out)
        return NULL;
    if (out_len)
        *out_len = (gsize)written;
    return out;
}

static char *text_from_utf32(const guint8 *data, gsize len, bool little,
                             gsize *out_len)
{
    if (len % 4 != 0)
        return NULL;

    gsize     units = len / 4;
    gunichar *u     = g_new(gunichar, units > 0 ? units : 1);

    for (gsize i = 0; i < units; i++) {
        guint8 a = data[4 * i], b = data[4 * i + 1];
        guint8 c = data[4 * i + 2], d = data[4 * i + 3];

        u[i] = little
                   ? ((guint32)a | ((guint32)b << 8) |
                      ((guint32)c << 16) | ((guint32)d << 24))
                   : (((guint32)a << 24) | ((guint32)b << 16) |
                      ((guint32)c << 8) | (guint32)d);
    }

    glong    written = 0;
    GError  *error   = NULL;
    char    *out     = g_ucs4_to_utf8(u, (glong)units, NULL, &written, &error);

    g_free(u);
    g_clear_error(&error);

    if (!out)
        return NULL;
    if (out_len)
        *out_len = (gsize)written;
    return out;
}

/* `len` bytes and a terminator.  Not `g_strndup`, which stops at the first NUL:
 * `File.Load` hands back every byte it read, and a binary file -- a Sysprof
 * capture the suite reads for its strings -- came back cut short. */
static char *bytes_copy(const char *data, gsize len)
{
    char *out = g_malloc(len + 1);

    memcpy(out, data, len);
    out[len] = '\0';
    return out;
}

/*
 * The text a file holds, whatever encoding the Windows tool that wrote it
 * chose.  Notepad, PowerShell 5.1 and Visual Studio all offer a UTF-8 BOM, and
 * older Windows writes UTF-16LE with one; a `.btp`, a `.form` or a source file
 * that arrives that way is still the text it looks like, and refusing it with
 * `Unexpected token '\ufeff'` says nothing a person can act on.
 *
 * **Only a BOM is a promise.**  Bytes with no BOM are copied untouched, so a
 * Latin-1 source file keeps its bytes (the IDE's foreign-file test depends on
 * that) and a binary file read as text still reaches the parser as itself.  A
 * UTF-16/32 file whose units do not decode falls back to its bytes for the same
 * reason: the parser's complaint names the file, where a silent empty string
 * would not.
 */
char *bta_text_from_bytes(const char *data, gsize len, gsize *out_len)
{
    const guint8 *b = (const guint8 *)data;
    char         *out = NULL;

    if (!data)
        return NULL;

    /* UTF-32's BOMs come first: FF FE 00 00 would otherwise read as UTF-16LE
     * whose first character is U+0000. */
    if (len >= 4 && b[0] == 0xFF && b[1] == 0xFE && b[2] == 0x00 && b[3] == 0x00)
        out = text_from_utf32(b + 4, len - 4, TRUE, out_len);
    else if (len >= 4 && b[0] == 0x00 && b[1] == 0x00 &&
             b[2] == 0xFE && b[3] == 0xFF)
        out = text_from_utf32(b + 4, len - 4, FALSE, out_len);
    else if (len >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) {
        if (out_len)
            *out_len = len - 3;
        return bytes_copy(data + 3, len - 3);
    } else if (len >= 2 && b[0] == 0xFF && b[1] == 0xFE)
        out = text_from_utf16(b + 2, len - 2, TRUE, out_len);
    else if (len >= 2 && b[0] == 0xFE && b[1] == 0xFF)
        out = text_from_utf16(b + 2, len - 2, FALSE, out_len);

    if (out)
        return out;

    if (out_len)
        *out_len = len;
    return bytes_copy(data, len);
}

/* A file's whole contents, or NULL. Both hosts and the metadata host read
 * their sources through it. */
char *bta_read_file(const char *path, size_t *len)
{
    char  *data = NULL;
    gsize  n    = 0;

    if (!g_file_get_contents(path, &data, &n, NULL))
        return NULL;

    /* Text is what every caller of this wants: a `.btp`, a `.form`, a source
     * file, a `.po`.  `File.LoadBytes` is the road for bytes. */
    char *text = bta_text_from_bytes(data, n, &n);

    g_free(data);
    if (!text)
        return NULL;
    if (len)
        *len = n;
    return text;
}

/* Promise callbacks and other microtasks only run when we pump them. */
void bta_drain_jobs(JSRuntime *rt)
{
    JSContext *cctx;
    for (;;) {
        int rc = JS_ExecutePendingJob(rt, &cctx);
        if (rc <= 0) {
            if (rc < 0)
                bta_dump_error(cctx);
            break;
        }
    }
}

/* An ASCII identifier: what a class path is made of, and what a `.form`
 * names a control with. Here because every host -- the metadata host too --
 * validates a class name before it looks one up (bta_language.c). */
bool bta_is_identifier(const char *s)
{
    if (!s || !*s || (!g_ascii_isalpha(*s) && *s != '_' && *s != '$'))
        return false;
    for (const char *p = s; *p; p++)
        if (!g_ascii_isalnum(*p) && *p != '_' && *p != '$')
            return false;
    return true;
}

/*
 * `Printer.Papers`: the sheets a document lays itself out on, in whole points,
 * the same table in both hosts.
 *
 * It was asked of GTK (`gtk_paper_size_get_width`), which the console host
 * does not have, so `lib/report` kept a copy of its own to paginate a
 * `ReportDocument` with no display -- the table this was made to stop being
 * written twice. The three are standard sizes and need no toolkit: A4 and A5
 * are ISO millimetres, Letter is inches, and 72 points to the inch is a PDF
 * page's unit. Rounded to whole points, as the GTK answer was, because a
 * quarter of a point is the noise of the millimetre conversion and not a
 * size anybody lays out to. tests/headless.sh holds both hosts to 595x842,
 * 612x792 and 420x595, which is what GTK answered.
 */
JSValue bta_papers_new(JSContext *ctx)
{
    static const struct { const char *name; double w_mm, h_mm; } sheets[] = {
        { "A4",     210.0, 297.0 },
        { "Letter", 215.9, 279.4 },   /* 8.5 x 11 in */
        { "A5",     148.0, 210.0 },
    };
    JSValue out = JS_NewObject(ctx);

    for (size_t i = 0; i < G_N_ELEMENTS(sheets); i++) {
        JSValue sheet = JS_NewObject(ctx);

        JS_SetPropertyStr(ctx, sheet, "Width",
                          JS_NewInt32(ctx, (int)(sheets[i].w_mm * 72.0 / 25.4 + 0.5)));
        JS_SetPropertyStr(ctx, sheet, "Height",
                          JS_NewInt32(ctx, (int)(sheets[i].h_mm * 72.0 / 25.4 + 0.5)));
        JS_SetPropertyStr(ctx, out, sheets[i].name, sheet);
    }
    return out;
}

/*
 * How long the main loop has been free, in microseconds: the time it slept, in
 * full, and of the work of each turn TURN_COUNTS_US at most -- so a program that
 * is always busy reaches the end of a deadline too, by turns. A source that is
 * never ready, ahead of every other so that no ready one keeps GLib from asking
 * it.
 */
#define TURN_COUNTS_US 10000

static struct {
    gint64 free;
    gint64 asked;     /* when the loop was about to sleep */
    gint64 woke;      /* when it woke; 0 once that turn is counted */
} loop_free;

static gboolean loop_free_prepare(GSource *source, gint *timeout)
{
    (void)source;
    *timeout = -1;
    loop_free.asked = g_get_monotonic_time();
    if (loop_free.woke)
        loop_free.free += MIN(loop_free.asked - loop_free.woke, TURN_COUNTS_US);
    loop_free.woke = 0;
    return FALSE;
}

static gboolean loop_free_check(GSource *source)
{
    (void)source;
    loop_free.woke = g_get_monotonic_time();
    loop_free.free += loop_free.woke - loop_free.asked;
    return FALSE;
}

static gboolean loop_free_dispatch(GSource *source, GSourceFunc fn, gpointer data)
{
    (void)source;
    (void)fn;
    (void)data;
    return G_SOURCE_CONTINUE;
}

static GSourceFuncs loop_free_funcs = {
    .prepare  = loop_free_prepare,
    .check    = loop_free_check,
    .dispatch = loop_free_dispatch,
};

/* `bta.h` says what for. */
bool bta_deadline_waits(BtaDeadline *d, int ms)
{
    static GSource *watch;

    if (!watch) {
        watch = g_source_new(&loop_free_funcs, sizeof(GSource));
        g_source_set_static_name(watch, "bintana: how free the loop is");
        g_source_set_priority(watch, G_MININT);
        g_source_attach(watch, NULL);
    }
    if (!d->waiting) {
        d->waiting = true;
        d->from    = loop_free.free;
        return true;
    }
    return loop_free.free - d->from < (gint64)ms * 1000;
}
