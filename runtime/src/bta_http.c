/*
 * Http -- a native HTTP client over libsoup3.
 *
 * Phase 1: `Http.Client({BaseUrl, Headers, Timeout, FollowRedirects})` holding
 * its own SoupSession, plus `Request/Get/Post` (async, two callbacks) and
 * `RequestWait/GetWait/PostWait` (blocking, answering with a record).
 * `Http.Get/...` are shorthands on a shared default client.
 * Phase 2: the remaining verbs, `Auth` (Basic, preemptive -- libsoup3 has no
 * session authenticate signal and its replacement wants a challenge round
 * trip), `Language` (Accept-Language) and `Proxy` off.
 *
 * Two callbacks, Exec-style: 4xx/5xx go to onDone (it is an answer),
 * transport/DNS/TLS/timeout go to onError. Body is always Bytes.
 *
 * Optional at build time (BTA_HAVE_SOUP); without it Http exists and says
 * which package is missing -- the bta_sqlite.c mold.
 */
#include "bta.h"

#include <glib/gstdio.h>
#include <string.h>

#ifdef BTA_HAVE_SOUP
#include <libsoup/soup.h>

static SoupSession *http_default_session = NULL;
static SoupSession *http_default_sync_session = NULL;

/*
 * A session that asks the system for its proxy -- through the runtime's
 * resolver (`bta_system_proxy_resolver`, bta_proxy.c), not GIO's default: the
 * machine's own addresses go direct, and on Windows the answer is Windows'
 * own rather than a WPAD discovery that cost every process its first three
 * seconds. Every `soup_session_new()` here was GIO's default before.
 */
static void http_use_system_proxy(SoupSession *sess)
{
    GProxyResolver *resolver = bta_system_proxy_resolver();

    soup_session_set_proxy_resolver(sess, resolver);
    g_object_unref(resolver);
}

static SoupSession *http_system_session_new(void)
{
    SoupSession *sess = soup_session_new();

    if (sess)
        http_use_system_proxy(sess);
    return sess;
}

/* A worker's blocking calls get a session of their own: the process-global
 * one is shared with the main thread, and a `SoupSession` is not thread-safe.
 * Lazy, and freed with the thread that made it. */
static GPrivate http_worker_sync_key = G_PRIVATE_INIT(g_object_unref);

static SoupSession *http_sync_session(JSContext *ctx)
{
    if (!bta_task_is_worker(ctx))
        return http_default_sync_session;

    SoupSession *sess = g_private_get(&http_worker_sync_key);

    if (!sess) {
        sess = http_system_session_new();
        g_private_set(&http_worker_sync_key, sess);
    }
    return sess;
}

/*
 * What a client was told to trust besides the system's store.
 *
 * **Two relations to one file, and the difference is what the file is.** `Ca` is
 * an issuer: the server's certificate must be *signed by* this one, and the host
 * must be in it -- which is `g_tls_certificate_verify`, GLib's own chain check,
 * measured. `Cert` is the server's certificate itself and must be *byte for
 * byte* that one, which is `g_tls_certificate_is_same`: the pinning the issue
 * asked for, and a stronger statement than a fingerprint, since a fingerprint
 * only names the certificate while the file *is* it.
 *
 * **Both are read when they are assigned, not per request.** A path that cannot
 * be read is refused where it was written, and the file is not on the road that
 * would otherwise be `failing — the same rule `bta_file_path` and the `Add`
 * conversion follow.
 *
 * **Immutable once built, refcounted, and held by the client *and* every job in
 * flight.** A request outlives the local that made it -- `const c = Http.Client();
 * c.Get(url, …)` -- so a job cannot read the client's fields, and the Wait road
 * has no job at all and needs one. A shared, refcounted value is what makes both
 * the same line; a second copy of the client into the job would be a third
 * answer to "what does this client trust".
 */
typedef struct {
    int             refcount;
    GTlsCertificate *ca;    /* `Ca`, or NULL */
    char           *ca_path;
    GTlsCertificate *cert;  /* `Cert`, or NULL */
    char           *cert_path;
    GTlsCertificate *client_cert; /* `ClientCert`, or NULL */
    char           *client_cert_path;
} HttpTlsTrust;

static HttpTlsTrust *http_tls_ref(HttpTlsTrust *t)
{
    if (t)
        t->refcount++;
    return t;
}

static void http_tls_unref(HttpTlsTrust *t)
{
    if (!t || --t->refcount > 0)
        return;
    g_clear_object(&t->ca);
    g_clear_object(&t->cert);
    g_clear_object(&t->client_cert);
    g_free(t->ca_path);
    g_free(t->cert_path);
    g_free(t->client_cert_path);
    g_free(t);
}

/* One certificate file, or an exception naming it. `GTlsCertificate` reads PEM
 * and DER, so a path to either works and a file that is not a certificate says
 * so in GLib's own words. */
static GTlsCertificate *http_tls_cert(JSContext *ctx, const char *path, const char *who)
{
    GError         *err  = NULL;
    GTlsCertificate *cert = g_tls_certificate_new_from_file(path, &err);

    if (!cert) {
        JS_ThrowTypeError(ctx, "%s: cannot read the certificate '%s': %s", who, path,
                          bta_gerror_text(err));
        g_clear_error(&err);
        return NULL;
    }
    return cert;
}

/* Whether a loaded certificate carries its private key, in the file or on a
 * PKCS#11 token. `private-key` is readable since GLib 2.70, under the floor. */
static bool http_tls_has_key(GTlsCertificate *cert)
{
    GByteArray *key = NULL;
    char       *uri = NULL;
    bool        has;

    g_object_get(cert, "private-key", &key, "private-key-pkcs11-uri", &uri, NULL);
    has = key != NULL || (uri && *uri);
    if (key)
        g_byte_array_unref(key);
    g_free(uri);
    return has;
}

/* One client, two sessions. A pooled connection answers on the context it
 * was made under: the async one's is the default loop, which outlives every
 * request, while each Wait runs on a context of its own that is gone before
 * the next call. Sharing one session between the two poisons the pool in both
 * directions -- a Wait borrowing an async connection, or async borrowing a
 * Wait's, wedges instead of answering -- so each family pools with its own
 * and a Wait takes a fresh connection on top (`NEW_CONNECTION`, never
 * borrowing at all). Measured against https, where reuse is real; over plain
 * HTTP/1.0 the pool never fills and none of this shows. */
typedef struct {
    SoupSession *sess;       /* async flights, on the default context */
    SoupSession *sess_sync;  /* blocking Waits, on contexts of their own */
    char        *base_url;   /* NULL for none */
    JSValue      headers;    /* defaults object, duplicated -- reported via gc_mark */
    int          timeout_ms; /* our guard; 0 waits forever */
    bool         follow;     /* true by default */
    bool         http1;      /* ask for HTTP/1.1; false by default */
    char        *language;   /* Accept-Language; NULL sends none */
    char        *user_agent; /* User-Agent; NULL sends none (and some servers
                              * refuse the nameless, with a 402 and no body) */
    bool         proxy_off;  /* true: direct, no system proxy */
    char        *proxy_url;   /* a proxy of our own; NULL is system or off */
    char        *auth_user;  /* client credentials; NULL asks for none */
    char        *auth_pass;
    bool         cookies;    /* true: a jar shared by both sessions */
    SoupCookieJar *jar;      /* owned while cookies are on */
    HttpTlsTrust *tls;       /* `Tls`; NULL trusts exactly the system's store */
    int           log_level; /* SoupLoggerLogLevel; NONE is off */
    int           idle_ms;   /* 0 is soup's own default (60 s) */
    int           max_conns;     /* constructor-only: soup takes them once */
    int           max_per_host;
    char         *socket_path;   /* constructor-only: every connection goes there */
    goffset       max_size;  /* `MaxSize`: what an answer may hold in memory; 0 none */
} HttpClientData;

static JSClassID http_client_class_id;

/*
 * An answer written to a file as it arrives (`SaveTo`), shared by the callback
 * verbs and the blocking ones: read a block, write it to `<path>.<hex>.part`,
 * read the next; at the end close, rename over `path`, and say so. Memory is one
 * block whatever the size of the file -- the buffered road held the whole body
 * twice (soup's `GBytes` and the `Bytes` copied out of it), which for a 4 GB
 * image is 8 GB.
 *
 * **The chain owns itself.** Every step has one operation outstanding with this
 * as its data, so it is freed by the step that ends it and never by its owner:
 * an owner that goes first (`Stop`, teardown) sets `orphan` and cancels, and the
 * next completion cleans the `.part` up and frees without calling anybody.
 */
typedef struct HttpSave HttpSave;
typedef void (*HttpSaveTick)(HttpSave *s, bool report, gpointer data);
typedef void (*HttpSaveEnd)(HttpSave *s, GError *err, bool local, gpointer data);

struct HttpSave {
    GInputStream  *in;        /* soup's body */
    GOutputStream *out;       /* the `.part`, while it is open */
    GFile         *dest;
    GFile         *part;      /* NULL until made, and again once renamed */
    GBytes        *chunk;     /* the block being written */
    GCancellable  *cancel;    /* the flight's own */
    GByteArray    *mem;       /* the answer, when it goes to memory (no `dest`) */
    goffset        max;       /* what memory may hold; 0 is no ceiling */
    goffset        received;  /* bytes written so far */
    goffset        total;     /* the declared length, or -1 */
    gint64         reported;  /* monotonic time of the last report */
    goffset        said;      /* `received` as of the last report: the end says the rest */
    bool           orphan;
    guint          place_ms;  /* how long the rename may wait for the file to be let go */
    bool           over;      /* nothing more comes from the line: a tick disarms the guard */
    HttpSaveTick   tick;      /* when a block arrives and after it is written, `report` at most ten a second; may be NULL */
    HttpSaveEnd    end;       /* once: NULL error is the file in place */
    gpointer       data;
};

typedef struct {
    JSContext    *ctx;
    JSValue       on_line;   /* Stream's per-line callback; UNDEFINED on the rest */
    JSValue       on_progress; /* `Progress`, with `SaveTo`; UNDEFINED otherwise */
    JSValue       on_done;
    JSValue       on_error;
    JSValue       handle;
    SoupSession  *sess;      /* referenced for the flight */
    SoupMessage  *msg;
    GCancellable *cancellable;
    /* A streamed 2xx is read off `feed` a block at a time and cut into lines
     * out of `pending` (`after_cr`: the last block ended on a `\r`, so a `\n`
     * opening the next one is the same line end); a streamed anything-else is
     * read whole into `Body` instead (`http_job_read_body`), because an error
     * page is an answer and not a feed. NULL on the buffered road. */
    GInputStream *feed;
    GByteArray   *pending;
    bool          after_cr;
    goffset       max_size;  /* `MaxSize`: what `Body` may hold; 0 is no ceiling */
    guint         guard;
    BtaDeadline   deadline;  /* the grace of an expired `guard` */
    int           id;
    bool          timed_out;
    /* Answered already: the callbacks run before the job is freed (so a
     * handler asking the handle what happened is answered), and a Stop from
     * inside one must find nothing left to signal -- the reaped mold. */
    bool          finished;
    /*
     * Whether this job is inside its own line callback, and whether it was
     * freed while it was.
     *
     * **A stream is routinely stopped from within its own callback**: the
     * line that says the turn ended is exactly where an application stops
     * following. `File.Watch` learned this the hard way and the comment at
     * `bta_sys.c:420` is the long version -- the job was freed and then read
     * back by the lines after the call. So a free in here only *marks*, and
     * the frame that owns the job does it once it is finished with it.
     */
    bool          calling;
    bool          dead;
    char         *who;       /* the caller's name, for the error text */
    char         *url;       /* what was asked, for the same */
    /* What this flight was told to trust, referenced -- the client can be gone
     * before the answer lands, so the job cannot read its fields. */
    HttpTlsTrust *tls;
    /* `SaveTo`: where the answer goes, the chain writing it while it runs,
     * and what it wrote once it has. `guard_ms` is the silence a download is
     * allowed: its guard is armed again by every block. */
    char         *save_path;
    HttpSave     *save;
    goffset       saved_len;
    bool          saved;
    int           guard_ms;
} HttpJob;

static GList *http_jobs;
static int    http_next_id = 1;

/* ------------------------------------------------------------------ jobs */

static void http_job_free(HttpJob *job)
{
    http_jobs = g_list_remove(http_jobs, job);

    /*
     * Freed from inside its own line callback: mark, and let the reading frame
     * do it. The mark lives here rather than at each caller because there are
     * three of them already -- the two deliverers and the teardown -- and a
     * fourth added later would reopen the segfault in silence. Coming off
     * `http_jobs` first is what makes that safe: the teardown's `while
     * (http_jobs)` still terminates, and a second `Stop()` answers false.
     */
    if (job->calling) {
        job->dead = true;
        return;
    }

    /* Before anything else: a guard firing on a freed job is the UAF. */
    if (job->guard)
        g_source_remove(job->guard);

    /* A download still writing is told it has nobody to answer: its next
     * completion removes the `.part` and frees it (`HttpSave`). */
    if (job->save) {
        job->save->orphan = true;
        g_cancellable_cancel(job->save->cancel);
        job->save = NULL;
    }

    /* A feed still talking is let go of: its read is cancelled -- it holds the
     * stream, and comes back to find the job gone (`http_job_alive`) -- and
     * the stream closes as it goes, instead of leaving the socket held. */
    if (job->feed) {
        g_cancellable_cancel(job->cancellable);
        g_clear_object(&job->feed);
    }
    g_clear_pointer(&job->pending, g_byte_array_unref);

    JS_FreeValue(job->ctx, job->on_line);
    JS_FreeValue(job->ctx, job->on_progress);
    JS_FreeValue(job->ctx, job->on_done);
    JS_FreeValue(job->ctx, job->on_error);
    JS_FreeValue(job->ctx, job->handle);
    g_clear_object(&job->msg);
    g_clear_object(&job->cancellable);
    if (job->sess)
        g_object_unref(job->sess);
    g_free(job->who);
    g_free(job->url);
    g_free(job->save_path);
    http_tls_unref(job->tls);
    g_free(job);
}

/* Still ours? A stream has a read armed on it for its whole life, and the
 * teardown frees jobs with those reads outstanding -- the completion still
 * fires, with `data` pointing at freed memory. Every live job is on
 * `http_jobs` and a freed one is off it before anything else happens, so
 * membership is the liveness test; the list is one request deep in practice.
 * (`on_exec_line` gets away without this by returning on CANCELLED, which
 * works only because its teardown cancels first.) */
static bool http_job_alive(HttpJob *job)
{
    return g_list_find(http_jobs, job) != NULL;
}

static HttpClientData *http_client_data(JSValueConst v)
{
    return JS_GetOpaque(v, http_client_class_id);
}

static void http_client_finalizer(JSRuntime *rt, JSValue v)
{
    HttpClientData *c = JS_GetOpaque(v, http_client_class_id);

    if (!c)
        return;
    if (c->sess)
        g_object_unref(c->sess);
    if (c->sess_sync)
        g_object_unref(c->sess_sync);
    if (c->jar)
        g_object_unref(c->jar);
    http_tls_unref(c->tls);
    g_free(c->proxy_url);
    g_free(c->base_url);
    g_free(c->socket_path);
    /* The runtime is what a finalizer is handed, and freeing against it is
     * what the value wants -- no context has to be kept beside it. */
    JS_FreeValueRT(rt, c->headers);
    g_free(c->language);
    g_free(c->user_agent);
    g_free(c->auth_user);
    g_free(c->auth_pass);
    g_free(c);
}

/* The defaults object is a strong reference living in an opaque slot, so the
 * collector is told about it: without this a `Headers` object that reaches
 * back to its own client is a cycle nothing can see, and the pair leaks for
 * the life of the program. The Action/MenuItem mold. */
static void http_client_gc_mark(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    HttpClientData *c = JS_GetOpaque(v, http_client_class_id);

    if (c)
        JS_MarkValue(rt, c->headers, mark);
}

/* Basic credentials as the wire wants them. libsoup3 removed the session's
 * `authenticate` signal (it errors when connected), and its replacement --
 * recording an auth built from a challenge -- is a second round trip driven
 * from here for a scheme almost no JSON API speaks. A 401/407 from anything
 * else is answered, like any other status. */
static void http_apply_auth(SoupMessage *msg, const char *user, const char *pass)
{
    char *joined;
    char *coded;
    char *value;

    if (!user)
        return;
    joined = g_strconcat(user, ":", pass ? pass : "", NULL);
    coded = g_base64_encode((const guchar *)joined, strlen(joined));
    value = g_strconcat("Basic ", coded, NULL);
    /* Before the declared headers, so an explicit Authorization wins: the
     * specific spelling beats the general one. */
    soup_message_headers_replace(soup_message_get_request_headers(msg),
                                 "Authorization", value);
    g_free(joined);
    g_free(coded);
    g_free(value);
}

/* Soup's lines end where they started: async traffic may call home (the
 * loop is the application's own), while a Wait's must never run JS -- its
 * context is private and its caller is blocked mid-call. */
static void http_log_strip(char *line)
{
    size_t n = strlen(line);

    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
        line[--n] = '\0';
}

static void http_log_async(SoupLogger *logger, SoupLoggerLogLevel level, char direction,
                           const char *data, gpointer user_data)
{
    BtaApp *app = bta_current_app();
    char   *line = g_strdup(data ? data : "");

    (void)logger;
    (void)level;
    (void)direction;
    (void)user_data;
    http_log_strip(line);
    if (app && app->ctx)
        bta_log_debug(app->ctx, line);
    else
        bta_log_debug_plain(line);
    g_free(line);
}

static void http_log_sync(SoupLogger *logger, SoupLoggerLogLevel level, char direction,
                          const char *data, gpointer user_data)
{
    char *line = g_strdup(data ? data : "");

    (void)logger;
    (void)level;
    (void)direction;
    (void)user_data;
    http_log_strip(line);
    bta_log_debug_plain(line);
    g_free(line);
}

/* A session with the constructor-only knobs baked in: soup takes max-conns
 * once and never again, so both of a client's sessions are born with them.
 * Never NULL: `g_object_new` aborts rather than fail. */
static SoupSession *http_session_new(int max_conns, int max_per_host,
                                     const char *socket_path)
{
    /* **`SocketPath` is soup's `remote-connectable`**: every connection the
     * session opens goes to that socket, whatever host the URL names (it
     * still says who the request is for, in `Host:`). Construct-only in soup
     * too, which is why it is a constructor option here. */
#ifdef G_OS_WIN32
    GSocketConnectable *remote = NULL;     /* refused by the constructor */

    (void)socket_path;
#else
    GSocketConnectable *remote = socket_path
        ? G_SOCKET_CONNECTABLE(g_unix_socket_address_new(socket_path)) : NULL;
#endif
    SoupSession *sess = soup_session_new_with_options(
        "max-conns", (guint)max_conns,
        "max-conns-per-host", (guint)max_per_host,
        remote ? "remote-connectable" : NULL, remote,
        NULL);

    g_clear_object(&remote);

    /* `Http.Client()` with no options never reaches the apply below, so the
     * session is born asking the system -- this runtime's resolver, like
     * every other. */
    if (sess)
        http_use_system_proxy(sess);
    return sess;
}

/* Language, proxy, cookies and log live on the sessions; called at creation
 * and from the setters, since all four are mutable after it. Both sessions
 * are told alike, so a login through one is visible from the other -- except
 * the traffic log's printer, which is per family for the reason above.
 *
 * The jar lives on the async session and only visits the sync one: one
 * feature instance on two sessions at once corrupts the heap on the way out
 * (both session finalizers walk it), so a Wait borrows it for the flight
 * instead -- exclusive by construction, since a Wait freezes the loop every
 * async flight is parked on. */
static void http_client_apply_session(HttpClientData *c)
{
    GProxyResolver *resolver;
    SoupSession    *pair[2];
    int             n = 0;

    if (!c)
        return;
    if (c->sess)
        pair[n++] = c->sess;
    if (c->sess_sync)
        pair[n++] = c->sess_sync;
    if (!c->cookies && c->jar) {
        g_clear_object(&c->jar);
    } else if (c->cookies && !c->jar) {
        c->jar = soup_cookie_jar_new();
    }
    for (int i = 0; i < n; i++) {
        soup_session_set_accept_language(pair[i], c->language);
        soup_session_set_user_agent(pair[i], c->user_agent);
        /* Soup counts seconds where we count milliseconds; 0 leaves its own
         * default alone. */
        if (c->idle_ms > 0)
            soup_session_set_idle_timeout(pair[i], (guint)((c->idle_ms + 999) / 1000));
        if (c->socket_path) {
            /* A local socket is never reached through a proxy. */
            resolver = G_PROXY_RESOLVER(g_simple_proxy_resolver_new(NULL, NULL));
            soup_session_set_proxy_resolver(pair[i], resolver);
            g_object_unref(resolver);
        } else if (c->proxy_url) {
            /* Ours, for every URI: a proxy of our own beats the system's. */
            resolver = G_PROXY_RESOLVER(g_simple_proxy_resolver_new(c->proxy_url, NULL));
            soup_session_set_proxy_resolver(pair[i], resolver);
            g_object_unref(resolver);
        } else if (c->proxy_off) {
            /* A resolver with nowhere to resolve to: direct, always. NULL
             * would ask for the system one back, which is the opposite. */
            resolver = G_PROXY_RESOLVER(g_simple_proxy_resolver_new(NULL, NULL));
            soup_session_set_proxy_resolver(pair[i], resolver);
            g_object_unref(resolver);
        } else {
            /* **The system's, which is not NULL.** libsoup 3 reads a NULL
             * resolver as *no proxies* (its GIR says so), and this branch
             * passed one under a comment saying the opposite -- so every
             * `Http.Client` went direct whatever the system said, while
             * `Http.Get` used the system's. Both ask the same resolver now. */
            http_use_system_proxy(pair[i]);
        }
        /* One jar at most, and only on the async session: taking it off and
         * putting it back on keeps a toggled flag from stacking. */
        soup_session_remove_feature_by_type(pair[i], SOUP_TYPE_COOKIE_JAR);
        if (c->jar && pair[i] == c->sess)
            soup_session_add_feature(pair[i], SOUP_SESSION_FEATURE(c->jar));
        /* Same for the traffic log -- except the printer, which follows the
         * family: async lines may reach the Handler, sync ones never do. */
        soup_session_remove_feature_by_type(pair[i], SOUP_TYPE_LOGGER);
        if (c->log_level != SOUP_LOGGER_LOG_NONE) {
            SoupLogger *logger = soup_logger_new((SoupLoggerLogLevel)c->log_level);

            soup_logger_set_printer(logger,
                                    pair[i] == c->sess ? http_log_async : http_log_sync,
                                    NULL, NULL);
            soup_session_add_feature(pair[i], SOUP_SESSION_FEATURE(logger));
            g_object_unref(logger);
        }
    }
}

/* ---------------------------------------------------------------- helpers */

static bool http_is_absolute(const char *url)
{
    return url && (g_str_has_prefix(url, "http://") || g_str_has_prefix(url, "https://"));
}

/* An int option off an object; fallback when absent. Garbage is refused via
 * bta_to_int -- a bare ToInt32 would silently read 0, the Margin trap -- so
 * this answers success and the caller unwinds on false. Negative refused by
 * the caller, which knows whether it means anything. */
static bool http_int_opt(JSContext *ctx, JSValueConst opts, const char *key,
                         int fallback, int *out)
{
    JSValue v;

    *out = fallback;
    if (!JS_IsObject(opts))
        return true;
    v = JS_GetPropertyStr(ctx, opts, key);
    if (JS_IsUndefined(v) || JS_IsNull(v)) {
        JS_FreeValue(ctx, v);
        return true;
    }
    int32_t n = 0;

    if (!bta_to_int(ctx, v, key, &n)) {
        JS_FreeValue(ctx, v);
        return false;
    }
    JS_FreeValue(ctx, v);
    *out = (int)n;
    return true;
}

static bool http_bool_opt(JSContext *ctx, JSValueConst opts, const char *key,
                          bool fallback, bool *present)
{
    if (!JS_IsObject(opts)) {
        if (present)
            *present = false;
        return fallback;
    }
    JSValue v = JS_GetPropertyStr(ctx, opts, key);
    bool out = fallback;

    if (JS_IsUndefined(v) || JS_IsNull(v)) {
        if (present)
            *present = false;
    } else {
        if (present)
            *present = true;
        out = JS_ToBool(ctx, v) > 0;
    }
    JS_FreeValue(ctx, v);
    return out;
}

/* What an options object may name. One table, because the two argument
 * splits below both have to answer "body or options?" about the same object,
 * and a key added to one list and not the other is a request that quietly
 * posts its own options as JSON -- which is what `FollowRedirects` did while
 * it was only in the async list. */
static const char *const HTTP_OPT_KEYS[] = {
    "Query", "Headers", "Timeout", "FollowRedirects", "ContentType", "Body", "Auth",
    "Http1", "SaveTo", "Progress", "MaxSize",
    /* Not an option any more -- the token is the last argument -- but named
     * here so `PostWait(url, { Cancellable: c })` is read as the options it
     * was meant as and refused, instead of being posted as the body. */
    "Cancellable",
};

/* True when the object names any of them: then it is options, not a body. */
static bool http_looks_like_opts(JSContext *ctx, JSValueConst v)
{
    if (!JS_IsObject(v) || JS_IsArray(v) || JS_IsFunction(ctx, v))
        return false;
    for (unsigned i = 0; i < G_N_ELEMENTS(HTTP_OPT_KEYS); i++) {
        JSValue k = JS_GetPropertyStr(ctx, v, HTTP_OPT_KEYS[i]);
        bool    named = !JS_IsUndefined(k);

        JS_FreeValue(ctx, k);
        if (named)
            return true;
    }
    return false;
}

/* opts.Query ({k:v}) appended escaped. Never interpolates. */
static char *http_with_query(JSContext *ctx, const char *url, JSValueConst opts)
{
    if (!JS_IsObject(opts))
        return g_strdup(url);
    JSValue q = JS_GetPropertyStr(ctx, opts, "Query");

    if (!JS_IsObject(q) || JS_IsArray(q) || JS_IsFunction(ctx, q)) {
        JS_FreeValue(ctx, q);
        return g_strdup(url);
    }

    JSPropertyEnum *tab = NULL;
    uint32_t        len = 0;
    GString        *out = g_string_new(url);
    bool            first = (strchr(url, '?') == NULL);

    if (JS_GetOwnPropertyNames(ctx, &tab, &len, (JSValue)q,
                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
        for (uint32_t i = 0; i < len; i++) {
            const char *k = JS_AtomToCString(ctx, tab[i].atom);
            JSValue     v = JS_GetProperty(ctx, q, tab[i].atom);

            /* A parameter with no value is not sent: `{ page: undefined }` went
             * out as `page=undefined`, a query nobody wrote. */
            if (JS_IsUndefined(v) || JS_IsNull(v)) {
                if (k)
                    JS_FreeCString(ctx, k);
                JS_FreeValue(ctx, v);
                continue;
            }

            const char *vs = JS_ToCString(ctx, v);

            /* A value that cannot become text is a refusal, and not a skipped
             * parameter with the conversion's exception left pending. */
            if (!vs) {
                JS_ThrowTypeError(ctx, "Query: the value of '%s' is not text",
                                  k ? k : "?");
                if (k)
                    JS_FreeCString(ctx, k);
                JS_FreeValue(ctx, v);
                JS_FreePropertyEnum(ctx, tab, len);
                JS_FreeValue(ctx, q);
                g_string_free(out, TRUE);
                return NULL;
            }

            char *ek = k ? g_uri_escape_string(k, NULL, TRUE) : NULL;
            char *ev = g_uri_escape_string(vs, NULL, TRUE);

            /* `first` moves only when an entry really went in: it used to be
             * cleared even for a skipped one, so the next parameter came out
             * with `&` on a URL that had no `?` yet. */
            if (ek && ev) {
                g_string_append_printf(out, "%c%s=%s", first ? '?' : '&', ek, ev);
                first = false;
            }
            if (k)
                JS_FreeCString(ctx, k);
            JS_FreeCString(ctx, vs);
            g_free(ek);
            g_free(ev);
            JS_FreeValue(ctx, v);
        }
            JS_FreePropertyEnum(ctx, tab, len);
    }
    JS_FreeValue(ctx, q);
    return g_string_free(out, FALSE);
}

static char *http_resolve_url(HttpClientData *c, const char *url)
{
    if (http_is_absolute(url) || !c || !c->base_url || !c->base_url[0])
        return g_strdup(url);

    /* /a/ + /b = /a/b : one slash between them, never two or none. */
    bool base_slash = g_str_has_suffix(c->base_url, "/");
    bool path_slash = url[0] == '/';

    if (base_slash && path_slash)
        return g_strconcat(c->base_url, url + 1, NULL);
    if (!base_slash && !path_slash)
        return g_strconcat(c->base_url, "/", url, NULL);
    return g_strconcat(c->base_url, url, NULL);
}

/* Auth is { User, Password } or nothing: dups on success, throws naming the
 * offender. Missing either half is a refusal rather than an empty password. */
static bool http_parse_auth(JSContext *ctx, JSValueConst v, const char *who,
                            char **user, char **pass)
{
    JSValue     u;
    JSValue     p;
    const char *us;
    const char *ps;

    *user = NULL;
    *pass = NULL;
    if (JS_IsUndefined(v) || JS_IsNull(v))
        return true;
    if (!JS_IsObject(v) || JS_IsArray(v) || JS_IsFunction(ctx, v)) {
        JS_ThrowTypeError(ctx, "%s: Auth must be an object with User and Password", who);
        return false;
    }
    u = JS_GetPropertyStr(ctx, v, "User");
    p = JS_GetPropertyStr(ctx, v, "Password");
    us = (JS_IsUndefined(u) || JS_IsNull(u)) ? NULL : JS_ToCString(ctx, u);
    ps = (JS_IsUndefined(p) || JS_IsNull(p)) ? NULL : JS_ToCString(ctx, p);
    if ((!JS_IsUndefined(u) && !JS_IsNull(u) && !us) ||
        (!JS_IsUndefined(p) && !JS_IsNull(p) && !ps)) {
        JS_FreeValue(ctx, u);
        JS_FreeValue(ctx, p);
        return false;
    }
    if (!us || !ps) {
        JS_ThrowTypeError(ctx, "%s: Auth needs a User and a Password", who);
        if (us)
            JS_FreeCString(ctx, us);
        if (ps)
            JS_FreeCString(ctx, ps);
        JS_FreeValue(ctx, u);
        JS_FreeValue(ctx, p);
        return false;
    }
    *user = g_strdup(us);
    *pass = g_strdup(ps);
    JS_FreeCString(ctx, us);
    JS_FreeCString(ctx, ps);
    JS_FreeValue(ctx, u);
    JS_FreeValue(ctx, p);
    if (!*user || !*pass) {
        g_free(*user);
        g_free(*pass);
        *user = *pass = NULL;
        JS_ThrowPlainError(ctx, "%s: out of memory", who);
        return false;
    }
    return true;
}

/* Whose credentials a flight answers with: the request's own when it names
 * any, else the client's. Copied, so neither outlives this call by reference. */
static bool http_resolve_auth(JSContext *ctx, HttpClientData *c, JSValueConst opts,
                              const char *who, char **user, char **pass)
{
    *user = NULL;
    *pass = NULL;
    if (JS_IsObject(opts)) {
        JSValue a = JS_GetPropertyStr(ctx, opts, "Auth");
        bool    named = !JS_IsUndefined(a) && !JS_IsNull(a);
        bool    ok = named ? http_parse_auth(ctx, a, who, user, pass) : true;

        JS_FreeValue(ctx, a);
        if (!ok)
            return false;
        if (named)
            return true;
    }
    if (c && c->auth_user) {
        *user = g_strdup(c->auth_user);
        *pass = g_strdup(c->auth_pass ? c->auth_pass : "");
        if (!*user || !*pass) {
            g_free(*user);
            g_free(*pass);
            *user = *pass = NULL;
            JS_ThrowPlainError(ctx, "%s: out of memory", who);
            return false;
        }
    }
    return true;
}

/* ------------------------------------------------------- Multipart */

/* A file upload as a value: fields and files appended in code, sent as the
 * body of a POST/PUT/PATCH. The boundary is soup's, made when the message is
 * built -- so one Multipart posts twice, and an explicit ContentType beside
 * one is refused rather than breaking the framing silently. */
typedef struct {
    SoupMultipart *mp;
    /* A parsed upload borrows nothing: when the parts came out of a request
     * body, whatever they were read from rides along until this does. */
    GBytes        *flat;
} HttpMultipart;

static JSClassID http_multipart_class_id;

static HttpMultipart *http_multipart_data(JSValueConst v)
{
    return JS_VALUE_GET_TAG(v) == JS_TAG_OBJECT
        ? JS_GetOpaque(v, http_multipart_class_id) : NULL;
}

static bool http_is_multipart(JSValueConst v)
{
    return http_multipart_data(v) != NULL;
}

static void http_multipart_finalizer(JSRuntime *rt, JSValue v)
{
    HttpMultipart *m = JS_GetOpaque(v, http_multipart_class_id);

    (void)rt;
    if (!m)
        return;
    soup_multipart_free(m->mp);
    if (m->flat)
        g_bytes_unref(m->flat);
    g_free(m);
}

static JSValue http_multipart_construct(JSContext *ctx, JSValueConst new_target,
                                        int argc, JSValueConst *argv)
{
    JSValue proto;
    JSValue obj;
    HttpMultipart *m;

    (void)new_target;
    if (argc > 0)
        return JS_ThrowTypeError(ctx, "Multipart takes no arguments");
    proto = JS_GetClassProto(ctx, http_multipart_class_id);
    obj = JS_NewObjectProtoClass(ctx, proto, http_multipart_class_id);
    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj))
        return obj;
    m = g_new0(HttpMultipart, 1);
    m->mp = soup_multipart_new("multipart/form-data");
    if (!m->mp) {
        JS_FreeValue(ctx, obj);
        g_free(m);
        return JS_ThrowPlainError(ctx, "Multipart: out of memory");
    }
    JS_SetOpaque(obj, m);
    return obj;
}

/* ------------------------------------------------- text that becomes a header */

/*
 * What libsoup will not put in a header it drops: a line on stderr with the
 * whole value in it -- the key it was -- and the request goes out without. A
 * key read from a file ends in a newline, and the server's 401 was the only
 * sign. So every text on its way to a header is asked here first, and the
 * sentence never quotes a value. A NUL is ours to see: C cut the text there.
 */
static bool http_header_text_ok(JSContext *ctx, const char *s, size_t len,
                                const char *who, const char *what)
{
    const char *bad = memchr(s, '\0', len)                          ? "a null character"
                    : memchr(s, '\n', len) || memchr(s, '\r', len)  ? "a line break"
                                                                    : NULL;

    if (bad)
        bta_throw_text(ctx, "%s: %s has %s in it", who, what, bad);
    return !bad;
}

/* The same from a value: the text, to free with JS_FreeCString, or NULL with
 * the exception pending. */
static const char *http_header_cstring(JSContext *ctx, JSValueConst v,
                                       const char *who, const char *what)
{
    size_t      len = 0;
    const char *s   = JS_ToCStringLen(ctx, &len, v);

    if (s && !http_header_text_ok(ctx, s, len, who, what)) {
        JS_FreeCString(ctx, s);
        return NULL;
    }
    return s;
}

static bool http_header_name_ok(JSContext *ctx, const char *k, size_t len, const char *who)
{
    if (!len) {
        bta_throw_text(ctx, "%s: a header has an empty name", who);
        return false;
    }
    if (strlen(k) != len || strcspn(k, " \t\r\n:") != len) {
        bta_throw_text(ctx, "%s: '%s' is not a header's name: it has a space, a colon, "
                            "a line break or a null character in it", who, k);
        return false;
    }
    return true;
}

/*
 * An object of headers, checked and then put on `hdrs` -- or only checked, with
 * NULL, where a client or a socket is handed the object it will send later. All
 * of it is read before any of it is put, so a refusal leaves the message as it
 * was.
 */
static bool http_headers_put(JSContext *ctx, JSValueConst h, SoupMessageHeaders *hdrs,
                             const char *who)
{
    JSPropertyEnum *tab = NULL;
    uint32_t        len = 0;
    bool            ok  = true;

    if (JS_GetOwnPropertyNames(ctx, &tab, &len, h,
                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0)
        return false;

    GPtrArray *pairs = g_ptr_array_new_with_free_func(g_free);   /* name, value, ... */

    for (uint32_t i = 0; ok && i < len; i++) {
        size_t      klen = 0;
        const char *k    = JS_AtomToCStringLen(ctx, &klen, tab[i].atom);

        if (!k || !http_header_name_ok(ctx, k, klen, who)) {
            JS_FreeCString(ctx, k);
            ok = false;
            break;
        }

        JSValue     v    = JS_GetProperty(ctx, h, tab[i].atom);
        size_t      vlen = 0;
        const char *vs   = JS_IsException(v) ? NULL : JS_ToCStringLen(ctx, &vlen, v);
        char       *what = g_strdup_printf("the value of header '%s'", k);

        if (!vs) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            bta_throw_text(ctx, "%s: %s is not text", who, what);
            ok = false;
        } else if (!http_header_text_ok(ctx, vs, vlen, who, what)) {
            ok = false;
        } else {
            g_ptr_array_add(pairs, g_strdup(k));
            g_ptr_array_add(pairs, g_strdup(vs));
        }
        g_free(what);
        JS_FreeCString(ctx, vs);
        JS_FreeCString(ctx, k);
        JS_FreeValue(ctx, v);
    }
    JS_FreePropertyEnum(ctx, tab, len);

    for (guint i = 0; ok && hdrs && i + 1 < pairs->len; i += 2)
        soup_message_headers_replace(hdrs, pairs->pdata[i], pairs->pdata[i + 1]);
    g_ptr_array_unref(pairs);
    return ok;
}

static JSValue http_multipart_field(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    HttpMultipart *m = http_multipart_data(this_val);
    const char    *name;
    const char    *value;

    if (!m)
        return JS_ThrowTypeError(ctx, "Field: not a Multipart");
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "Field(name, value) needs both");
    name = http_header_cstring(ctx, argv[0], "Multipart.Field", "the name");
    value = name ? JS_ToCString(ctx, argv[1]) : NULL;
    if (!name || !value) {
        if (name)
            JS_FreeCString(ctx, name);
        if (value)
            JS_FreeCString(ctx, value);
        return JS_EXCEPTION;
    }
    soup_multipart_append_form_string(m->mp, name, value);
    JS_FreeCString(ctx, name);
    JS_FreeCString(ctx, value);
    return JS_DupValue(ctx, this_val);
}

static JSValue http_multipart_file(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    HttpMultipart *m = http_multipart_data(this_val);
    const char    *name = NULL;
    const char    *filename = NULL;
    const char    *ctype = NULL;
    char          *ctype_free = NULL;
    const uint8_t *data = NULL;
    size_t         len = 0;
    const char    *text = NULL;
    size_t         text_len = 0;
    GBytes        *bytes;

    if (!m)
        return JS_ThrowTypeError(ctx, "File: not a Multipart");
    if (argc < 3)
        return JS_ThrowTypeError(ctx, "File(name, filename, body, [contentType]) needs three");
    name = http_header_cstring(ctx, argv[0], "Multipart.File", "the name");
    filename = name ? http_header_cstring(ctx, argv[1], "Multipart.File", "the file name") : NULL;
    if (!name || !filename) {
        if (name)
            JS_FreeCString(ctx, name);
        if (filename)
            JS_FreeCString(ctx, filename);
        return JS_EXCEPTION;
    }
    data = bta_bytes_get(argv[2], &len);
    if (!data) {
        if (!JS_IsString(argv[2])) {
            JS_FreeCString(ctx, name);
            JS_FreeCString(ctx, filename);
            return JS_ThrowTypeError(ctx, "File: body must be text or Bytes");
        }
        text = JS_ToCStringLen(ctx, &text_len, argv[2]);
        if (!text) {
            JS_FreeCString(ctx, name);
            JS_FreeCString(ctx, filename);
            return JS_EXCEPTION;
        }
        data = (const uint8_t *)text;
        len = text_len;
    }
    if (argc > 3 && !JS_IsUndefined(argv[3]) && !JS_IsNull(argv[3])) {
        const char *cs = http_header_cstring(ctx, argv[3], "Multipart.File", "the content type");

        /* A failed conversion leaves its exception pending: report that. */
        if (!cs) {
            JS_FreeCString(ctx, name);
            JS_FreeCString(ctx, filename);
            if (text)
                JS_FreeCString(ctx, text);
            return JS_EXCEPTION;
        }
        ctype_free = g_strdup(cs);
        ctype = ctype_free;
        JS_FreeCString(ctx, cs);
    }
    if (!ctype)
        ctype = "application/octet-stream";
    bytes = g_bytes_new(data, len);
    soup_multipart_append_form_file(m->mp, name, filename, ctype, bytes);
    g_bytes_unref(bytes);
    JS_FreeCString(ctx, name);
    JS_FreeCString(ctx, filename);
    if (text)
        JS_FreeCString(ctx, text);
    g_free(ctype_free);
    return JS_DupValue(ctx, this_val);
}

static JSValue http_multipart_get_length(JSContext *ctx, JSValueConst this_val)
{
    HttpMultipart *m = http_multipart_data(this_val);

    if (!m)
        return JS_ThrowTypeError(ctx, "Length: not a Multipart");
    return JS_NewInt32(ctx, soup_multipart_get_length(m->mp));
}

/* One part read back: name, filename and type as text, the bytes as Bytes. */
static JSValue http_multipart_part(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    HttpMultipart      *m = http_multipart_data(this_val);
    int32_t             idx = 0;
    int                 n;
    SoupMessageHeaders *ph = NULL;
    GBytes             *pb = NULL;
    char               *dispo = NULL;
    GHashTable         *params = NULL;
    const char         *name;
    const char         *filename;
    const char         *ctype;
    gsize               blen = 0;
    const void         *bdata;
    JSValue             o;

    if (!m)
        return JS_ThrowTypeError(ctx, "Part: not a Multipart");
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Part(index) needs an index");
    if (!bta_to_int(ctx, argv[0], "Part", &idx))
        return JS_EXCEPTION;
    n = soup_multipart_get_length(m->mp);
    if (idx < 0 || idx >= n)
        return JS_ThrowRangeError(ctx, "Part: index %d is beyond %d parts", idx, n);
    if (!soup_multipart_get_part(m->mp, idx, &ph, &pb))
        return JS_ThrowPlainError(ctx, "Part: cannot read part %d", idx);
    soup_message_headers_get_content_disposition(ph, &dispo, &params);
    name = (params && g_hash_table_lookup(params, "name"))
        ? (const char *)g_hash_table_lookup(params, "name") : "";
    filename = (params && g_hash_table_lookup(params, "filename"))
        ? (const char *)g_hash_table_lookup(params, "filename") : "";
    ctype = soup_message_headers_get_content_type(ph, NULL);
    bdata = pb ? g_bytes_get_data(pb, &blen) : NULL;

    o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "Name", JS_NewString(ctx, name));
    JS_SetPropertyStr(ctx, o, "Filename", JS_NewString(ctx, filename));
    JS_SetPropertyStr(ctx, o, "Type", JS_NewString(ctx, ctype ? ctype : ""));
    JS_SetPropertyStr(ctx, o, "Data", bta_bytes_new(ctx, bdata, blen ? blen : 0));
    g_free(dispo);
    if (params)
        g_hash_table_unref(params);
    return o;
}

static const JSCFunctionListEntry multipart_props[] = {
    /* Field(name, value) -> Multipart
     *   one text part; answers the upload, for chaining
     */
    JS_CFUNC_DEF("Field", 2, http_multipart_field),
    /* File(name, filename, body, [contentType]) -> Multipart
     *   one file part; `body` is text or
     *   [`Bytes`](docs/reference/globals/Bytes.md),
     *   `application/octet-stream` unless told
     */
    JS_CFUNC_DEF("File",  4, http_multipart_file),
    /* Part(index) -> { Name, Filename, Type, Data }
     *   one part read back: `{ Name, Filename, Type, Data }`, `Data` as
     *   `Bytes`. Past the end is refused
     */
    JS_CFUNC_DEF("Part",  1, http_multipart_part),
    /* Length
     *   how many parts
     */
    JS_CGETSET_DEF("Length", http_multipart_get_length, NULL),
};

static const JSClassDef multipart_def = {
    "Multipart",
    .finalizer = http_multipart_finalizer,
};

static void http_multipart_init(JSContext *ctx, JSValue global)
{
    JS_NewClassID(JS_GetRuntime(ctx), &http_multipart_class_id);
    JS_NewClass(JS_GetRuntime(ctx), http_multipart_class_id, &multipart_def);

    JSValue proto = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, proto, multipart_props, G_N_ELEMENTS(multipart_props));
    JS_SetClassProto(ctx, http_multipart_class_id, proto);

    JSValue ctor = JS_NewCFunction2(ctx, http_multipart_construct, "Multipart", 0,
                                    JS_CFUNC_constructor, 0);

    JS_SetConstructor(ctx, ctor, proto);
    JS_SetPropertyStr(ctx, global, "Multipart", ctor);
}

/* Headers must be an object when present; request wins over client defaults. */
static bool http_apply_headers(JSContext *ctx, SoupMessage *msg, HttpClientData *c,
                               JSValueConst opts, const char *who)
{
    SoupMessageHeaders *hdrs = soup_message_get_request_headers(msg);

    /* Client defaults first, so the request overwrites them. */
    const JSValueConst layers[2] = {
        (c && !JS_IsUndefined(c->headers)) ? c->headers : JS_UNDEFINED,
        JS_IsObject(opts) ? JS_GetPropertyStr(ctx, opts, "Headers") : JS_UNDEFINED,
    };

    for (int l = 0; l < 2; l++) {
        JSValueConst h = layers[l];
        bool owned = (l == 1);

        if (JS_IsUndefined(h) || JS_IsNull(h)) {
            if (owned)
                JS_FreeValue(ctx, h);
            continue;
        }
        if (!JS_IsObject(h) || JS_IsArray(h) || JS_IsFunction(ctx, h)) {
            if (owned)
                JS_FreeValue(ctx, h);
            /* The first layer may already be on the message; the caller
             * discards it rather than unwinding header by header. */
            JS_ThrowTypeError(ctx, "%s: Headers must be an object", who);
            return false;
        }

        bool put = http_headers_put(ctx, h, hdrs, who);

        if (owned)
            JS_FreeValue(ctx, h);
        if (!put)
            return false;
    }
    return true;
}

/* Body + content type. Answers false with an exception pending; on true
 * `*out` is a referenced GBytes, or NULL when there is no body -- the house
 * shape (`bind_one` in bta_sqlite.c), rather than a pointer value that is
 * neither a buffer nor nothing. */
static bool http_body_bytes(JSContext *ctx, JSValueConst body, JSValueConst opts,
                            const char **ctype_out, char **ctype_free, const char *who,
                            GBytes **out)
{
    *ctype_out = NULL;
    *ctype_free = NULL;
    *out = NULL;

    const char *opt_ct = NULL;
    char       *opt_ct_free = NULL;

    if (JS_IsObject(opts)) {
        JSValue cv = JS_GetPropertyStr(ctx, opts, "ContentType");

        if (!JS_IsUndefined(cv) && !JS_IsNull(cv)) {
            const char *cs = http_header_cstring(ctx, cv, who, "ContentType");

            /* A failed conversion leaves its exception pending: report that. */
            if (!cs) {
                JS_FreeValue(ctx, cv);
                return false;
            }
            opt_ct_free = g_strdup(cs);
            opt_ct = opt_ct_free;
            JS_FreeCString(ctx, cs);
        }
        JS_FreeValue(ctx, cv);
    }

    if (JS_IsUndefined(body) || JS_IsNull(body)) {
        g_free(opt_ct_free);
        return true;
    }

    size_t blen = 0;
    const uint8_t *bdata = bta_bytes_get(body, &blen);

    if (bdata) {
        *ctype_out = opt_ct ? opt_ct : "application/octet-stream";
        *ctype_free = opt_ct_free;
        *out = g_bytes_new(bdata, blen);
        return true;
    }

    if (JS_IsString(body)) {
        size_t len = 0;
        const char *s = JS_ToCStringLen(ctx, &len, body);

        if (!s) {
            g_free(opt_ct_free);
            return false;
        }
        *ctype_out = opt_ct ? opt_ct : "text/plain;charset=utf-8";
        *ctype_free = opt_ct_free;
        *out = g_bytes_new(s, len);
        JS_FreeCString(ctx, s);
        return true;
    }

    if (JS_IsObject(body)) {
        /* Canonical JSON, the File.SaveJson shape: indented by two, trailing \n. */
        JSValue space = JS_NewInt32(ctx, 2);
        JSValue js = JS_JSONStringify(ctx, body, JS_NULL, space);

        JS_FreeValue(ctx, space);
        if (JS_IsException(js)) {
            g_free(opt_ct_free);
            return false;
        }
        size_t len = 0;
        const char *s = JS_ToCStringLen(ctx, &len, js);

        JS_FreeValue(ctx, js);
        if (!s) {
            g_free(opt_ct_free);
            return false;
        }
        *ctype_out = opt_ct ? opt_ct : "application/json";
        *ctype_free = opt_ct_free;
        GString *g = g_string_new_len(s, (gssize)len);

        g_string_append_c(g, '\n');
        JS_FreeCString(ctx, s);
        *out = g_bytes_new(g->str, g->len);
        g_string_free(g, TRUE);
        return true;
    }

    g_free(opt_ct_free);
    JS_ThrowTypeError(ctx, "%s: body must be text, Bytes or an object", who);
    return false;
}

/* Soup writes the Content-Type when the body is set, which happens after the
 * declared headers are on the message -- so a `Content-Type` written by hand
 * would be silently replaced by the one the body's shape implies. This puts
 * the specific spelling back on top, the rule `Authorization` already
 * follows: what was named beats what was inferred. */
static void http_keep_declared_type(SoupMessageHeaders *hdrs, const char *declared)
{
    if (declared)
        soup_message_headers_replace(hdrs, "Content-Type", declared);
}

/* What the header layers said the type was, copied before the body overwrites
 * it. NULL when nobody named one. */
static char *http_declared_type(SoupMessageHeaders *hdrs)
{
    const char *ct = soup_message_headers_get_content_type(hdrs, NULL);

    return ct ? g_strdup(ct) : NULL;
}

typedef struct {
    JSContext *ctx;
    JSValue    obj;
} HttpHeadersWalk;

static void http_header_foreach(const char *name, const char *value, gpointer data)
{
    HttpHeadersWalk *w = data;
    char            *lower = g_ascii_strdown(name, -1);

    JS_SetPropertyStr(w->ctx, w->obj, lower, JS_NewString(w->ctx, value ? value : ""));
    g_free(lower);
}

static JSValue http_response_object(JSContext *ctx, SoupMessage *msg, GBytes *bytes)
{
    JSValue res = JS_NewObject(ctx);
    int status = (int)soup_message_get_status(msg);
    const char *reason = soup_message_get_reason_phrase(msg);

    JS_SetPropertyStr(ctx, res, "Status", JS_NewInt32(ctx, status));
    JS_SetPropertyStr(ctx, res, "Reason", JS_NewString(ctx, reason ? reason : ""));

    JSValue hobj = JS_NewObject(ctx);
    HttpHeadersWalk w = { ctx, hobj };

    soup_message_headers_foreach(soup_message_get_response_headers(msg),
                                 http_header_foreach, &w);
    JS_SetPropertyStr(ctx, res, "Headers", hobj);

    gsize len = 0;
    const void *data = bytes ? g_bytes_get_data(bytes, &len) : NULL;

    JS_SetPropertyStr(ctx, res, "Body", bta_bytes_new(ctx, data, len ? len : 0));

    GUri *uri = soup_message_get_uri(msg);
    char *ustr = uri ? g_uri_to_string(uri) : NULL;

    JS_SetPropertyStr(ctx, res, "Url", JS_NewString(ctx, ustr ? ustr : ""));
    g_free(ustr);
    return res;
}

/* Which of the seven words a failure gets. Read off the domain and the code:
 * matching on `err->message` instead would be reading the system's language
 * back, and on a Spanish desktop the English needle is never in the haystack
 * -- a Kind that is right only where it was written is worse than `Error`,
 * because it looks reliable. */
static const char *http_kind_for(GError *err)
{
    if (!err)
        return "Error";
    /* The soup domain is not only redirects: BAD_URI, PARSING and
     * UNSUPPORTED_URI_SCHEME live in it too, and calling `ftp://` a redirect
     * is a wrong answer rather than a vague one. */
    if (err->domain == soup_session_error_quark())
        return err->code == SOUP_SESSION_ERROR_TOO_MANY_REDIRECTS
            ? "Redirect" : "Error";
    if (err->domain == g_tls_error_quark())
        return "Tls";
    if (err->domain == G_IO_ERROR) {
        switch (err->code) {
        case G_IO_ERROR_HOST_NOT_FOUND:
        case G_IO_ERROR_HOST_UNREACHABLE:
        case G_IO_ERROR_PROXY_NOT_ALLOWED:
        case G_IO_ERROR_PROXY_AUTH_FAILED:
        case G_IO_ERROR_PROXY_NEED_AUTH:
        case G_IO_ERROR_PROXY_FAILED:
            return "Dns";
        case G_IO_ERROR_CONNECTION_REFUSED:
            return "Refused";
        case G_IO_ERROR_TIMED_OUT:
            return "Timeout";
        default:
            break;
        }
    }
    return "Error";
}

/* The one sentence a failure gets, in either spelling. */
static char *http_error_text(const char *who, const char *url, const char *detail)
{
    return g_strdup_printf("%s: cannot reach '%s': %s", who, url, detail);
}

/*
 * ...and the one for a server that **did** answer and then stopped: a status
 * arrived, and the body did not. "cannot reach" sent the reader to the
 * network for a server that was there -- examples/uptime said it of a local
 * server streaming slower than its Timeout. The record's `Status` carries the
 * answer it gave.
 */
static char *http_failure_text(const char *who, const char *url, const char *detail,
                               SoupMessage *msg)
{
    guint status = msg ? soup_message_get_status(msg) : 0;

    if (status > 0)
        return g_strdup_printf("%s: '%s' answered %u and then stopped: %s",
                               who, url, status, detail);
    return http_error_text(who, url, detail);
}

/* The record a callback is handed, from a sentence already made. */
static JSValue http_error_record(JSContext *ctx, const char *msg, const char *kind,
                                 int status)
{
    JSValue e = JS_NewObject(ctx);

    JS_SetPropertyStr(ctx, e, "Message", JS_NewString(ctx, msg));
    JS_SetPropertyStr(ctx, e, "Kind", JS_NewString(ctx, kind));
    JS_SetPropertyStr(ctx, e, "Status", JS_NewInt32(ctx, status));
    return e;
}

/* The thrown twin of the record, from a sentence already made -- through
 * `bta_throw_text`, since one with a URL and a path in it outgrows 255 bytes. */
static JSValue http_throw_text(JSContext *ctx, const char *msg, const char *kind,
                               int status)
{
    JSValue ex;

    bta_throw_text(ctx, "%s", msg);
    ex = JS_GetException(ctx);
    if (JS_IsObject(ex)) {
        JS_SetPropertyStr(ctx, ex, "Kind", JS_NewString(ctx, kind));
        JS_SetPropertyStr(ctx, ex, "Status", JS_NewInt32(ctx, status));
    }
    return JS_Throw(ctx, ex);
}


/* ------------------------------------------------------- saving to a file */

#define HTTP_SAVE_CHUNK     (64 * 1024)
#define HTTP_SAVE_REPORT_US (100 * 1000)   /* `Progress` at most ten times a second */
/* How long an expired guard waits for what may already be in the socket before
 * it times the flight out; see `on_http_guard`. Half a second, not a few tens
 * of milliseconds: on Windows' loaded CI runner the read completion that
 * follows a held loop took more than the first 100 ms grace. */
#define HTTP_GUARD_CONFIRM_MS 500

/*
 * **What an answer may hold in memory: 256 MiB unless asked** (`MaxSize`, per
 * call or on the client; `0` is no ceiling). The buffered verbs read into
 * `Body`, and a server that never stops -- or a small gzip that inflates to
 * gigabytes -- grew the process until the system killed it; `Gzip`, `Zip` and
 * the server's `MaxBody` already had their ceilings. A declared length past it
 * is refused before a byte is read; anything else is counted as it arrives,
 * decoded. `SaveTo` is not counted: it goes to the disk, a block at a time.
 */
#define HTTP_MAX_SIZE_DEFAULT ((goffset)256 * 1024 * 1024)

G_DEFINE_QUARK(bta-http-too-large, http_too_large)

static char *http_too_large_text(const char *who, const char *url, goffset max)
{
    return g_strdup_printf("%s: the answer from '%s' is larger than MaxSize (%"
                           G_GINT64_FORMAT " bytes) -- raise it with { MaxSize }, "
                           "or write it to a file with { SaveTo }",
                           who, url, (gint64)max);
}

/* `MaxSize` as the call asks, else `fallback` (the client's, or the default).
 * A number of bytes; `0` and `Infinity` are no ceiling, which is `*max` 0. */
static bool http_max_opt(JSContext *ctx, JSValueConst opts, goffset fallback,
                         const char *who, goffset *max)
{
    *max = fallback;
    if (!JS_IsObject(opts))
        return true;

    JSValue v = JS_GetPropertyStr(ctx, opts, "MaxSize");
    double  d = 0;

    if (JS_IsUndefined(v) || JS_IsNull(v)) {
        JS_FreeValue(ctx, v);
        return true;
    }

    bool ok = bta_to_number(ctx, v, "MaxSize", &d);

    JS_FreeValue(ctx, v);
    if (!ok)
        return false;
    if (!(d >= 0)) {
        JS_ThrowRangeError(ctx, "%s: MaxSize is a number of bytes, 0 or more", who);
        return false;
    }
    *max = d >= 9.0e18 ? 0 : (goffset)d;
    return true;
}

/* A failure on our side of the download -- the disk, not the network -- is
 * said as one: "cannot reach" about a URL that answered would send the reader
 * looking at the wrong end. */
static char *http_save_error_text(const char *who, const char *url,
                                  const char *path, const char *detail)
{
    return g_strdup_printf("%s: cannot save '%s' to '%s': %s", who, url, path, detail);
}

/*
 * `SaveTo` and `Progress`, read and refused before anything is sent: a folder
 * that is not there is a mistake to report now, not after the download.
 * `*path` is NULL when the answer goes to memory as always.
 */
static bool http_save_opts(JSContext *ctx, JSValueConst opts, const char *method,
                           bool stream, const char *who,
                           char **path, JSValue *progress)
{
    *path     = NULL;
    *progress = JS_UNDEFINED;
    if (!JS_IsObject(opts))
        return true;

    JSValue sv = JS_GetPropertyStr(ctx, opts, "SaveTo");
    JSValue pv = JS_GetPropertyStr(ctx, opts, "Progress");
    bool    saving  = !JS_IsUndefined(sv) && !JS_IsNull(sv);
    bool    tracked = !JS_IsUndefined(pv) && !JS_IsNull(pv);
    bool    ok      = false;

    if (tracked && !JS_IsFunction(ctx, pv)) {
        JS_ThrowTypeError(ctx, "%s: Progress is a function (received, total)", who);
    } else if (!saving && tracked) {
        JS_ThrowTypeError(ctx, "%s: Progress goes with SaveTo -- it counts what is "
                          "written to the file", who);
    } else if (!saving) {
        ok = true;
    } else if (!JS_IsString(sv)) {
        JS_ThrowTypeError(ctx, "%s: SaveTo is a path, as a string", who);
    } else if (stream) {
        JS_ThrowTypeError(ctx, "%s: SaveTo writes a whole answer to a file; "
                          "Stream hands it over line by line", who);
    } else if (!strcmp(method, "HEAD")) {
        JS_ThrowTypeError(ctx, "%s: a HEAD answer has no body to save", who);
    } else {
        const char *p = JS_ToCString(ctx, sv);

        if (p && !*p) {
            JS_ThrowTypeError(ctx, "%s: SaveTo is empty", who);
        } else if (p) {
            char *dir = g_path_get_dirname(p);

            if (!g_file_test(dir, G_FILE_TEST_IS_DIR))
                bta_throw_text(ctx, "%s: SaveTo: there is no folder '%s'", who, dir);
            else if (g_file_test(p, G_FILE_TEST_IS_DIR))
                bta_throw_text(ctx, "%s: SaveTo: '%s' is a folder", who, p);
            else {
                *path     = g_strdup(p);
                *progress = tracked ? JS_DupValue(ctx, pv) : JS_UNDEFINED;
                ok        = true;
            }
            g_free(dir);
        }
        JS_FreeCString(ctx, p);
    }
    JS_FreeValue(ctx, sv);
    JS_FreeValue(ctx, pv);
    return ok;
}

/* What `Progress` is told the whole will be: the declared length, or -1.
 * A compressed answer is decoded on the way in, so its `Content-Length` is
 * the size of something else and is not passed off as this one's. */
static goffset http_save_total(SoupMessage *msg)
{
    SoupMessageHeaders *h   = soup_message_get_response_headers(msg);
    const char         *enc = soup_message_headers_get_one(h, "Content-Encoding");

    if (enc && g_ascii_strcasecmp(enc, "identity"))
        return -1;
    if (soup_message_headers_get_encoding(h) != SOUP_ENCODING_CONTENT_LENGTH)
        return -1;
    return soup_message_headers_get_content_length(h);
}

/* How long the rename waits for another program to let the file go: `Stop` cuts
 * the first short, and the second is a caller standing still (`GetWait`). */
#define HTTP_SAVE_PLACE_MS       10000
#define HTTP_SAVE_PLACE_WAIT_MS  1000

/* `path` NULL reads the answer into memory instead, up to `max` (0: no
 * ceiling) -- the buffered verbs' road, and an error page's on the others. */
static HttpSave *http_save_new(GInputStream *in, const char *path, goffset max,
                               GCancellable *cancel, goffset total,
                               HttpSaveTick tick, HttpSaveEnd end, gpointer data)
{
    HttpSave *s = g_new0(HttpSave, 1);

    s->in       = in;                       /* taken */
    s->dest     = path ? g_file_new_for_path(path) : NULL;
    s->mem      = path ? NULL : g_byte_array_new();
    s->max      = max;
    s->cancel   = g_object_ref(cancel);
    s->total    = total;
    s->reported = g_get_monotonic_time();
    s->place_ms = HTTP_SAVE_PLACE_MS;
    s->tick     = tick;
    s->end      = end;
    s->data     = data;
    return s;
}

static void http_save_free(HttpSave *s)
{
    g_clear_object(&s->in);
    g_clear_object(&s->out);
    g_clear_object(&s->dest);
    g_clear_object(&s->part);
    g_clear_pointer(&s->chunk, g_bytes_unref);
    g_clear_pointer(&s->mem, g_byte_array_unref);
    g_clear_object(&s->cancel);
    g_free(s);
}

/*
 * **A download ends in one step, and off the program's thread as the rest is**:
 * the file closed, renamed into place, and on any failure its `.part` removed;
 * then the program is told, once.
 *
 * On Windows another program -- the antivirus is the usual one -- holds a file
 * just closed, and it can be neither renamed nor deleted until it lets go. The
 * wait for that ran on the program's thread, with the window stopped for up to
 * two seconds, and gave up after them: a download that had arrived whole was
 * lost and its `.part` stayed (CI, 2026-12-30). Here it can be as long as it
 * needs. The body itself is read on the program's thread, where soup lives.
 */
#define HTTP_SAVE_CLEAN_MS  1000        /* the delete, before the error is told */
#define HTTP_SAVE_LATER_MS  60000       /* ...and after, with nobody waiting */

typedef struct {
    HttpSave      *s;
    GOutputStream *out;
    char          *part;
    char          *dest;
    GError        *err;       /* why the file is not in place, or NULL */
    bool           local;     /* ...and whether the disk said so */
} HttpSaveFinish;

static gpointer http_save_clean_later(gpointer data)
{
    char *path = data;

    bta_graceful_fs_remove_for(path, true, HTTP_SAVE_LATER_MS, NULL);
    g_free(path);
    return NULL;
}

/* The `.part` goes: within `ms`, or as soon as whoever holds it lets go. */
static void http_save_clean(const char *part, guint ms)
{
    if (bta_graceful_fs_remove_for(part, true, ms, NULL) != 0)
        g_thread_unref(g_thread_new("http-part", http_save_clean_later, g_strdup(part)));
}

static void http_save_finish_thread(GTask *task, gpointer source, gpointer data,
                                    GCancellable *cancel)
{
    HttpSaveFinish *f = data;

    (void)source;
    if (f->out) {
        GError *why = NULL;

        if (!g_output_stream_close(f->out, NULL, &why) && !f->err) {
            f->err   = g_steal_pointer(&why);
            f->local = true;
        }
        g_clear_error(&why);
        g_clear_object(&f->out);     /* no handle of ours on what is renamed */
    }
    if (!f->err &&
        bta_graceful_fs_rename_for(f->part, f->dest, f->s->place_ms, cancel) != 0) {
        int why = errno;

        f->err   = g_error_new_literal(G_IO_ERROR, g_io_error_from_errno(why),
                                       g_strerror(why));
        f->local = why != ECANCELED;
    }
    if (f->err)
        http_save_clean(f->part, HTTP_SAVE_CLEAN_MS);
    g_task_return_boolean(task, TRUE);
}

static void on_http_save_finished(GObject *src, GAsyncResult *res, gpointer data)
{
    HttpSaveFinish *f = data;
    HttpSave       *s = f->s;

    (void)src;
    (void)res;                       /* the answer is `f` */
    if (!s->orphan)
        s->end(s, f->err, f->local, s->data);
    http_save_free(s);
    g_clear_error(&f->err);
    g_free(f->part);
    g_free(f->dest);
    g_free(f);
}

/*
 * The end of the chain. `err` NULL is a body that arrived whole. A failure
 * leaves nothing behind under any name, the promise `File.SaveBytes` makes;
 * `local` is the disk's (the reason is ours to say), anything else the flight's
 * (cancelled, timed out, the network).
 */
static void http_save_finish(HttpSave *s, const GError *err, bool local)
{
    char *part = s->part ? g_file_get_path(s->part) : NULL;

    if (!part || s->orphan) {
        if (s->out)
            g_output_stream_close(s->out, NULL, NULL);
        g_clear_object(&s->out);
        if (part)                    /* nobody waits, and the program may be going */
            http_save_clean(part, 0);
        g_free(part);
        if (!s->orphan)
            s->end(s, (GError *)err, local, s->data);
        http_save_free(s);
        return;
    }

    /* `Timeout` is the line's silence, and nothing more comes from it. */
    s->over = true;
    if (s->tick)
        s->tick(s, false, s->data);

    HttpSaveFinish *f = g_new0(HttpSaveFinish, 1);
    f->s     = s;
    f->out   = g_steal_pointer(&s->out);
    f->part  = part;
    f->dest  = g_file_get_path(s->dest);
    f->err   = err ? g_error_copy(err) : NULL;
    f->local = local;
    g_clear_object(&s->part);

    GTask *task = g_task_new(NULL, s->cancel, on_http_save_finished, f);

    /* What the thread did is what is told: a `Stop` that comes after the rename
     * finds the file there. */
    g_task_set_check_cancellable(task, FALSE);
    g_task_set_task_data(task, f, NULL);
    g_task_run_in_thread(task, http_save_finish_thread);
    g_object_unref(task);
}

static void http_save_read(HttpSave *s);

static void on_http_save_written(GObject *src, GAsyncResult *res, gpointer data)
{
    HttpSave *s   = data;
    GError   *err = NULL;
    gsize     n   = 0;

    g_clear_pointer(&s->chunk, g_bytes_unref);
    if (!g_output_stream_write_all_finish(G_OUTPUT_STREAM(src), res, &n, &err)) {
        http_save_finish(s, err, !g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED));
        g_clear_error(&err);
        return;
    }
    if (s->orphan) {
        http_save_finish(s, NULL, false);
        return;
    }
    s->received += (goffset)n;

    gint64 now    = g_get_monotonic_time();
    bool   report = now - s->reported >= HTTP_SAVE_REPORT_US;

    if (report) {
        s->reported = now;
        s->said     = s->received;
    }
    if (s->tick)
        s->tick(s, report, s->data);
    /* The tick runs the program's `Progress`, which may have stopped the
     * download or let go of everything; the cancel shows on the next read. */
    if (s->orphan) {
        http_save_finish(s, NULL, false);
        return;
    }
    http_save_read(s);
}

static void on_http_save_read(GObject *src, GAsyncResult *res, gpointer data)
{
    HttpSave *s   = data;
    GError   *err = NULL;
    GBytes   *b   = g_input_stream_read_bytes_finish(G_INPUT_STREAM(src), res, &err);

    if (!b) {
        http_save_finish(s, err, false);
        g_clear_error(&err);
        return;
    }
    if (s->orphan) {
        g_bytes_unref(b);
        http_save_finish(s, NULL, false);
        return;
    }
    if (g_bytes_get_size(b) == 0) {
        /* The end: one last report, so a bar reaches the end it is drawing,
         * and then the file is closed and put in place. */
        g_bytes_unref(b);
        /* Closed now, before anybody is told: closing is what ends the
         * message for soup, and its logger prints the body only then --
         * `send_and_read` did it before its callback, and a `Log: "body"`
         * that arrived after `onDone` would be a log of the past. */
        g_input_stream_close(s->in, NULL, NULL);
        s->over = true;               /* the guard first: `Progress` may take its time */
        if (s->tick)
            s->tick(s, true, s->data);
        if (s->orphan) {
            http_save_finish(s, NULL, false);
            return;
        }
        if (s->mem) {                     /* the answer is all in memory */
            s->end(s, NULL, false, s->data);
            http_save_free(s);
            return;
        }
        http_save_finish(s, NULL, false);
        return;
    }

    gsize         len;
    const guint8 *p = g_bytes_get_data(b, &len);

    if (s->mem) {
        /* Counted decoded, past any declared length: a compressed answer and
         * one that says nothing about its size are held to the same ceiling. */
        if (s->max > 0 && s->received + (goffset)len > s->max) {
            GError *big = g_error_new_literal(http_too_large_quark(), 0, "too large");

            g_bytes_unref(b);
            http_save_finish(s, big, false);
            g_error_free(big);
            return;
        }
        g_byte_array_append(s->mem, p, (guint)len);
        g_bytes_unref(b);
        s->received += (goffset)len;
        if (s->tick)
            s->tick(s, false, s->data);
        if (s->orphan) {
            http_save_finish(s, NULL, false);
            return;
        }
        http_save_read(s);
        return;
    }

    /*
     * **Arrived, before it is written**: the guard a download's `Timeout`
     * arms measures silence from the line, and the write below goes through
     * GIO's thread pool, which every other asynchronous file operation shares
     * -- a slow disk or a busy pool is not the server going quiet. Not a
     * report: no `Progress` runs from here, so nothing the program does can
     * intervene before the write. (This alone did not cure `testHttpSave` on
     * two CPUs; the confirmation in `on_http_guard` did.)
     */
    if (s->tick)
        s->tick(s, false, s->data);

    s->chunk = b;
    g_output_stream_write_all_async(s->out, p, len, G_PRIORITY_DEFAULT, s->cancel,
                                    on_http_save_written, s);
}

static void http_save_read(HttpSave *s)
{
    g_input_stream_read_bytes_async(s->in, HTTP_SAVE_CHUNK, G_PRIORITY_DEFAULT,
                                    s->cancel, on_http_save_read, s);
}

/*
 * The `.part` is made beside the destination -- the same folder, so the end is
 * a rename and not a copy across filesystems -- with a name nobody else has:
 * `G_FILE_CREATE` refuses one that exists, and a few tries with another
 * suffix settle it.
 */
static void http_save_start(HttpSave *s)
{
    if (s->mem) {
        http_save_read(s);
        return;
    }

    char   *dest = g_file_get_path(s->dest);
    GError *err  = NULL;

    for (int i = 0; i < 8 && !s->out; i++) {
        char  *name = g_strdup_printf("%s.%06x.part", dest,
                                      (unsigned)g_random_int_range(0, 0xFFFFFF));
        GFile *part = g_file_new_for_path(name);
        GFileOutputStream *out = g_file_create(part, G_FILE_CREATE_NONE, s->cancel, &err);

        g_free(name);
        if (out) {
            s->out  = G_OUTPUT_STREAM(out);
            s->part = part;
            break;
        }
        g_object_unref(part);
        if (!g_error_matches(err, G_IO_ERROR, G_IO_ERROR_EXISTS))
            break;
        g_clear_error(&err);
    }
    g_free(dest);
    if (!s->out) {
        /* Eight names taken in a row still has to be a failure: a NULL error
         * is what the end reads as the file in place. */
        if (!err)
            err = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_EXISTS, "exists");
        http_save_finish(s, err, !g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED));
        g_clear_error(&err);
        return;
    }
    http_save_read(s);
}

/* ------------------------------------------------------- async delivery */

/* The handle rides along as the second argument, in both callbacks: a form
 * with a button that can be pressed twice has more than one request in the
 * air, and `Stop()` asks rather than undoes -- the cancelled one still
 * answers, a turn later. Without something to compare, a handler cannot tell
 * the answer it is waiting for from the one it gave up on. */
/* What a saved answer adds to the record: where it went and how much went
 * there. `Body` stays, empty -- the record has one shape whatever the road. */
static void http_record_saved(JSContext *ctx, JSValueConst res, const char *path,
                              goffset len)
{
    JS_SetPropertyStr(ctx, res, "Saved", JS_NewString(ctx, path));
    JS_SetPropertyStr(ctx, res, "Length", JS_NewInt64(ctx, (int64_t)len));
}

static void http_deliver_done(HttpJob *job, GBytes *bytes)
{
    JSValue args[2];

    args[0] = http_response_object(job->ctx, job->msg, bytes);
    if (job->saved)
        http_record_saved(job->ctx, args[0], job->save_path, job->saved_len);
    args[1] = job->handle;
    job->finished = true;
    if (JS_IsObject(job->handle)) {
        JS_SetPropertyStr(job->ctx, job->handle, "Running", JS_FALSE);
    }
    if (JS_IsFunction(job->ctx, job->on_done)) {
        JSValue r = JS_Call(job->ctx, job->on_done, JS_UNDEFINED, 2, args);

        if (JS_IsException(r))
            bta_dump_error(job->ctx);
        JS_FreeValue(job->ctx, r);
        bta_drain_jobs(JS_GetRuntime(job->ctx));
    }
    JS_FreeValue(job->ctx, args[0]);
    http_job_free(job);
}

static void http_deliver_failure(HttpJob *job, const char *kind, const char *msg,
                                 int status);

static void http_deliver_error(HttpJob *job, const char *kind, const char *detail)
{
    char *msg    = http_failure_text(job->who, job->url, detail, job->msg);
    int   status = job->msg ? (int)soup_message_get_status(job->msg) : 0;

    http_deliver_failure(job, kind, msg, status);
    g_free(msg);
}

/* The error callback, with the sentence already made: "cannot reach" from
 * the one above, "cannot save" from a download whose disk said no, "larger
 * than MaxSize" -- with the status the server did answer -- from an answer
 * that would not fit. */
static void http_deliver_failure(HttpJob *job, const char *kind, const char *msg,
                                 int status)
{
    JSValue args[2];

    args[0] = http_error_record(job->ctx, msg, kind, status);
    args[1] = job->handle;
    job->finished = true;
    if (JS_IsObject(job->handle)) {
        JS_SetPropertyStr(job->ctx, job->handle, "Running", JS_FALSE);
        if (job->timed_out)
            JS_SetPropertyStr(job->ctx, job->handle, "TimedOut", JS_TRUE);
    }
    if (JS_IsFunction(job->ctx, job->on_error)) {
        JSValue r = JS_Call(job->ctx, job->on_error, JS_UNDEFINED, 2, args);

        if (JS_IsException(r))
            bta_dump_error(job->ctx);
        JS_FreeValue(job->ctx, r);
        bta_drain_jobs(JS_GetRuntime(job->ctx));
    } else if (JS_IsFunction(job->ctx, job->on_done) && !strcmp(kind, "Cancelled")) {
        /* A cancel with no onError is silence the caller asked for: drop it. */
    }
    JS_FreeValue(job->ctx, args[0]);
    http_job_free(job);
}

/* A failed read, in the words the caller gets. One place, because four
 * transports now end here -- the buffered read, the streamed send, each line
 * of a stream and the splice of an error page -- and a decision copied four
 * times is the drift `HTTP_OPT_KEYS` already has a paragraph about. A
 * cancelled flight is a Timeout or a Cancel depending on who asked, which is
 * the only thing the GError cannot say on its own. */
static void http_deliver_send_error(HttpJob *job, GError *err)
{
    const char *kind = NULL;
    char       *detail = NULL;

    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        if (job->timed_out) {
            kind = "Timeout";
            detail = g_strdup("timeout");
        } else {
            kind = "Cancelled";
            detail = g_strdup("cancelled");
        }
    } else {
        kind = http_kind_for(err);
        detail = g_strdup(bta_gerror_text(err));
    }
    http_deliver_error(job, kind, detail);
    g_free(detail);
}

/* The answer read whole into `Body`, as far as `MaxSize` lets it. */
static void on_http_body_end(HttpSave *s, GError *err, bool local, gpointer data)
{
    HttpJob *job = data;

    (void)local;
    job->save = NULL;                /* the chain frees itself */
    if (!err) {
        GBytes *bytes = g_byte_array_free_to_bytes(s->mem);

        s->mem = NULL;
        http_deliver_done(job, bytes);
        g_bytes_unref(bytes);
        return;
    }
    if (g_error_matches(err, http_too_large_quark(), 0)) {
        char *msg = http_too_large_text(job->who, job->url, job->max_size);

        http_deliver_failure(job, "TooLarge", msg,
                             (int)soup_message_get_status(job->msg));
        g_free(msg);
        return;
    }
    http_deliver_send_error(job, err);
}

/*
 * The body of an answer, into memory: the buffered verbs' `Body`, and the
 * error page a stream or a download is answered with. **A declared length
 * past `MaxSize` is refused before a byte is read**; the rest is counted as
 * it arrives (`HttpSave`, memory mode). Takes `in`.
 */
static void http_job_read_body(HttpJob *job, GInputStream *in)
{
    goffset declared = http_save_total(job->msg);

    if (job->max_size > 0 && declared > job->max_size) {
        char *msg = http_too_large_text(job->who, job->url, job->max_size);

        g_object_unref(in);
        http_deliver_failure(job, "TooLarge", msg,
                             (int)soup_message_get_status(job->msg));
        g_free(msg);
        return;
    }
    job->save = http_save_new(in, NULL, job->max_size, job->cancellable, declared,
                              NULL, on_http_body_end, job);
    http_save_start(job->save);
}

/* The headers of a buffered request: the body follows into memory. This was
 * `send_and_read` -- one call, and no way to stop reading at a ceiling. */
static void on_http_body_headers(GObject *src, GAsyncResult *res, gpointer data)
{
    HttpJob      *job = data;
    GError       *err = NULL;
    GInputStream *in;

    if (!http_job_alive(job)) {
        in = soup_session_send_finish(SOUP_SESSION(src), res, NULL);
        g_clear_object(&in);
        return;
    }
    in = soup_session_send_finish(job->sess, res, &err);
    if (!in) {
        http_deliver_send_error(job, err);
        g_clear_error(&err);
        return;
    }
    http_job_read_body(job, in);
}

/* ------------------------------------------------------------- streaming */

static void http_stream_read_next(HttpJob *job);

/*
 * One line, the `Exec` mold (`bta_sys.c:on_exec_line`) -- with two differences
 * that are worth the words, since the two functions otherwise read as twins.
 *
 * **CANCELLED does not return silently here.** In `Exec` a cancelled read
 * means the teardown already freed the job; in `Http` only the guard and
 * `Stop()` cancel, the job is alive and owes an answer, so a cancel goes
 * through the funnel and comes out as `Timeout` or `Cancelled` exactly as the
 * buffered road answers it. The teardown case is caught by `http_job_alive`
 * instead, one line up.
 *
 * **And a body that is not UTF-8 ends the flight** rather than being read as
 * EOF: this is the streamed twin of `Bytes.ToText()`, which refuses what is
 * not text instead of handing back mojibake.
 */
/*
 * **A line may be 1 MiB, and no more**, the ceiling `Socket` and `SerialPort`
 * put on theirs. `GDataInputStream` grew one with no newline in it until the
 * process died -- a server that sends a megabyte of base64 and never ends the
 * line, or one that is not a feed at all -- so the lines are cut here, from
 * blocks, and one that outgrows this ends the flight as `TooLarge`.
 */
#define HTTP_STREAM_LINE_MAX (1024 * 1024)

/* One line to `onLine`. False when the job went with it -- freed from inside
 * its own callback, and freed here now that the call is over. */
static bool http_stream_call_line(HttpJob *job, const guint8 *s, gsize n)
{
    if (!JS_IsFunction(job->ctx, job->on_line))
        return true;

    JSContext *ctx     = job->ctx;   /* read before the call: the job may not survive it */
    JSValue    argv[2] = { JS_NewStringLen(ctx, (const char *)s, n), job->handle };

    job->calling = true;

    JSValue r = JS_Call(ctx, job->on_line, JS_UNDEFINED, 2, (JSValueConst *)argv);

    if (JS_IsException(r))
        bta_dump_error(ctx);
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, argv[0]);
    bta_drain_jobs(JS_GetRuntime(ctx));   /* which can also stop this stream */
    job->calling = false;
    if (job->dead) {   /* freed while we were in there: now it is ours to do */
        http_job_free(job);
        return false;
    }
    return true;
}

/* A line that is not UTF-8 ends the flight, in the words the line reader
 * used to give it: the streamed twin of `Bytes.ToText()`. */
static bool http_stream_text(HttpJob *job, const guint8 *s, gsize n)
{
    if (g_utf8_validate((const char *)s, (gssize)n, NULL))
        return true;

    GError *err = g_error_new_literal(G_CONVERT_ERROR, G_CONVERT_ERROR_ILLEGAL_SEQUENCE,
                                      "not UTF-8");

    http_deliver_send_error(job, err);
    g_error_free(err);
    return false;
}

/*
 * The whole lines `pending` holds, one call each -- `\n`, `\r\n` and a lone
 * `\r` all end one (HTTP is a CRLF protocol, and a conforming SSE server may
 * use any of the three). Stops at a `Stop()` from inside a call: the next read
 * then completes CANCELLED and *that* answers, a turn later, as promised.
 * False when the job is gone.
 */
static bool http_stream_lines(HttpJob *job)
{
    GByteArray *p = job->pending;

    for (;;) {
        if (job->after_cr && p->len > 0) {
            if (p->data[0] == '\n')
                g_byte_array_remove_range(p, 0, 1);
            job->after_cr = false;
        }
        if (g_cancellable_is_cancelled(job->cancellable))
            return true;

        guint i = 0;

        while (i < p->len && p->data[i] != '\n' && p->data[i] != '\r')
            i++;
        if (i == p->len)
            return true;                  /* no whole line yet */

        guint end = i + 1;

        if (p->data[i] == '\r') {
            if (end < p->len && p->data[end] == '\n')
                end++;
            else if (end == p->len)
                job->after_cr = true;     /* its `\n` may open the next block */
        }
        if (!http_stream_text(job, p->data, i) ||
            !http_stream_call_line(job, p->data, i))
            return false;
        g_byte_array_remove_range(p, 0, end);
    }
}

static void on_http_stream_block(GObject *src, GAsyncResult *res, gpointer data)
{
    HttpJob *job = data;
    GError  *err = NULL;
    GBytes  *b;

    if (!http_job_alive(job)) {
        b = g_input_stream_read_bytes_finish(G_INPUT_STREAM(src), res, NULL);
        if (b)
            g_bytes_unref(b);
        return;
    }
    b = g_input_stream_read_bytes_finish(G_INPUT_STREAM(src), res, &err);
    if (!b) {
        http_deliver_send_error(job, err);
        g_clear_error(&err);
        return;
    }

    gsize         n;
    const guint8 *d = g_bytes_get_data(b, &n);

    if (n == 0) {
        g_bytes_unref(b);
        /* EOF. What is left is the last line, newline or not -- what the line
         * reader handed over too -- and then the record as always, with an
         * empty `Body`: what went out line by line is not sent a second time. */
        if (job->pending->len > 0 &&
            (!http_stream_text(job, job->pending->data, job->pending->len) ||
             !http_stream_call_line(job, job->pending->data, job->pending->len)))
            return;
        g_input_stream_close(job->feed, NULL, NULL);
        if (g_cancellable_is_cancelled(job->cancellable)) {
            GError *stop = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                               "cancelled");

            http_deliver_send_error(job, stop);
            g_error_free(stop);
            return;
        }
        http_deliver_done(job, NULL);
        return;
    }

    g_byte_array_append(job->pending, d, (guint)n);
    g_bytes_unref(b);
    if (!http_stream_lines(job))
        return;
    if (job->pending->len > HTTP_STREAM_LINE_MAX && !g_cancellable_is_cancelled(job->cancellable)) {
        char *msg = g_strdup_printf("%s: a line from '%s' is longer than %d bytes",
                                    job->who, job->url, HTTP_STREAM_LINE_MAX);

        http_deliver_failure(job, "TooLarge", msg,
                             (int)soup_message_get_status(job->msg));
        g_free(msg);
        return;
    }

    /*
     * Re-armed last, and that is the back-pressure: there is never more than
     * one read outstanding, so a slow handler slows the feed instead of
     * queueing it. A `Stop()` from inside a callback leaves the cancellable
     * cancelled, so this read completes CANCELLED on the next turn of the loop
     * and *that* frame answers -- which keeps the published promise that a
     * cancelled request still answers a turn later.
     */
    http_stream_read_next(job);
}

static void http_stream_read_next(HttpJob *job)
{
    g_input_stream_read_bytes_async(job->feed, HTTP_SAVE_CHUNK, G_PRIORITY_DEFAULT,
                                    job->cancellable, on_http_stream_block, job);
}


/*
 * The headers are in, and the body has not been read yet -- which is the one
 * moment at which the destination of those bytes can still be chosen.
 *
 * A 2xx is the feed the caller asked to follow. Anything else is an answer:
 * a 404's JSON, a 500's page. Shredding that into the line callback would put
 * the status in one callback and the explanation in the other, in pieces, with
 * nothing to tell those pieces from feed data -- so it is read whole and
 * delivered the way `Get` would have delivered it, with `onLine` never called.
 * The caller gets a fact for free: a line arriving at all means a 2xx.
 */
static void on_http_stream_headers(GObject *src, GAsyncResult *res, gpointer data)
{
    HttpJob      *job = data;
    GError       *err = NULL;
    GInputStream *in;

    if (!http_job_alive(job)) {
        in = soup_session_send_finish(SOUP_SESSION(src), res, NULL);
        g_clear_object(&in);
        return;
    }

    in = soup_session_send_finish(job->sess, res, &err);
    if (!in) {
        http_deliver_send_error(job, err);
        g_clear_error(&err);
        return;
    }

    if (SOUP_STATUS_IS_SUCCESSFUL(soup_message_get_status(job->msg))) {
        /*
         * **HTTP is a CRLF protocol and GLib's default newline is LF.** `Exec`
         * never had to know, because a pipe ends its lines with `\n`; a
         * conforming SSE server is allowed `\r\n`, and a line that kept its
         * carriage return would fail `JSON.parse` on the last character, and
         * the blank line between two events would never compare equal to "".
         * `http_stream_lines` takes all three ends.
         */
        job->feed    = in;                /* taken */
        job->pending = g_byte_array_new();
        http_stream_read_next(job);
        return;
    }

    http_job_read_body(job, in);
}

static gboolean on_http_guard(gpointer data);

/*
 * **A download's `Timeout` is silence, not length.** A 4 GB image takes as long
 * as the line takes, and what a caller needs to hear is that it stopped
 * arriving -- `curl --speed-time`, a browser's stalled download. So the guard is
 * armed again by the headers and by every block written; one that fires means
 * that many milliseconds with nothing.
 */
static void http_job_rearm(HttpJob *job)
{
    if (job->guard_ms <= 0)
        return;
    if (job->guard)
        g_source_remove(job->guard);     /* the timer, or its confirmation */
    job->deadline = (BtaDeadline){ 0 };
    job->guard = g_timeout_add((guint)job->guard_ms, on_http_guard, job);
}

static void on_http_save_tick(HttpSave *s, bool report, gpointer data)
{
    HttpJob *job = data;

    /* `Timeout` is the line's silence, and a download that is all here has no
     * more to hear: putting it in place is not timed. */
    if (!s->over) {
        http_job_rearm(job);
    } else if (job->guard) {
        g_source_remove(job->guard);
        job->guard = 0;
    }
    if (!report || !JS_IsFunction(job->ctx, job->on_progress))
        return;

    JSContext *ctx     = job->ctx;
    JSValue    argv[3] = { JS_NewInt64(ctx, (int64_t)s->received),
                           JS_NewInt64(ctx, (int64_t)s->total), job->handle };

    /* The `Stream` bargain: a `Stop` or anything else from inside the callback
     * finds the job alive, and a free asked for in there is done here. */
    job->calling = true;

    JSValue r = JS_Call(ctx, job->on_progress, JS_UNDEFINED, 3, (JSValueConst *)argv);

    if (JS_IsException(r))
        bta_dump_error(ctx);
    JS_FreeValue(ctx, r);
    bta_drain_jobs(JS_GetRuntime(ctx));
    job->calling = false;
    if (job->dead)
        http_job_free(job);          /* orphans `s`, which sees it on return */
}

static void on_http_save_end(HttpSave *s, GError *err, bool local, gpointer data)
{
    HttpJob *job = data;

    /* **What arrived since the last report is said before the end.** Reports
     * are ten a second at most, so a burst that came in under that and was
     * followed by nothing -- a stall, a deadline -- was never told: a stalled
     * download in examples/downloads showed an empty bar over 200 kB that had
     * arrived. Called here and not through `tick`, which also re-arms the
     * guard of a flight that is over. */
    if (s->received != s->said && JS_IsFunction(job->ctx, job->on_progress)) {
        JSContext *ctx     = job->ctx;
        JSValue    argv[3] = { JS_NewInt64(ctx, (int64_t)s->received),
                               JS_NewInt64(ctx, (int64_t)s->total), job->handle };

        s->said = s->received;
        job->calling = true;
        JSValue r = JS_Call(ctx, job->on_progress, JS_UNDEFINED, 3, (JSValueConst *)argv);
        if (JS_IsException(r))
            bta_dump_error(ctx);
        JS_FreeValue(ctx, r);
        bta_drain_jobs(JS_GetRuntime(ctx));
        job->calling = false;
        if (job->dead) {
            job->save = NULL;
            http_job_free(job);
            return;
        }
    }

    job->save = NULL;                /* the chain frees itself */
    if (!err) {
        job->saved     = true;
        job->saved_len = s->received;
        http_deliver_done(job, NULL);
        return;
    }
    if (local) {
        char *msg = http_save_error_text(job->who, job->url, job->save_path,
                                         bta_gerror_text(err));

        http_deliver_failure(job, "Error", msg, 0);
        g_free(msg);
        return;
    }
    http_deliver_send_error(job, err);
}

/* The headers of a download. A 2xx goes to the file; anything else is an
 * answer -- a 404's page -- and is read whole into `Body` with no file made,
 * exactly as `Stream` treats one. */
static void on_http_save_headers(GObject *src, GAsyncResult *res, gpointer data)
{
    HttpJob      *job = data;
    GError       *err = NULL;
    GInputStream *in;

    if (!http_job_alive(job)) {
        in = soup_session_send_finish(SOUP_SESSION(src), res, NULL);
        g_clear_object(&in);
        return;
    }

    in = soup_session_send_finish(job->sess, res, &err);
    if (!in) {
        http_deliver_send_error(job, err);
        g_clear_error(&err);
        return;
    }
    http_job_rearm(job);

    if (!SOUP_STATUS_IS_SUCCESSFUL(soup_message_get_status(job->msg))) {
        http_job_read_body(job, in);
        return;
    }

    job->save = http_save_new(in, job->save_path, 0, job->cancellable,
                              http_save_total(job->msg),
                              on_http_save_tick, on_http_save_end, job);
    http_save_start(job->save);
}

/*
 * **A guard that expires is confirmed before it cancels.** The guard and the
 * reads it measures are sources of one main loop, so a loop the program kept
 * busy -- half a second in somebody's handler -- comes back to an expired guard
 * *and* a block waiting in the socket, both ready, and whichever GLib
 * dispatched first decided. The guard won often enough to kill a download that
 * never went quiet: `testHttpSave`'s `/slow` (a block every 100 ms, Timeout
 * 500) failed in the full suite on CI's runners and on two CPUs here, never
 * alone. Traced: the guard dispatched 70 ms after its own deadline, the loop
 * having been held, with the stream's next block already sent.
 *
 * So the first expiry only starts a grace, 500 ms of a loop that is free
 * (`bta_deadline_waits`): anything already
 * waiting is read first, and a block that arrives rearms the guard, which
 * removes the confirmation. Only a guard still expired once that grace is over
 * times the flight out. A whole-flight Timeout is treated alike: an answer that
 * arrived during the stall completes, and its free removes the confirmation.
 *
 * **A timeout and not an idle.** The first version of this was `g_idle_add`, on
 * the reasoning that an idle runs when the loop has nothing more urgent. A
 * program with a source that is *always* ready -- a `Timer` of 0 ms, which the
 * widget suite's sanitizer run had -- never lets the loop idle, so the
 * confirmation ran after the stall itself and the download completed instead
 * of timing out. Measured: a stalled download with `Timeout` 500 and a 0 ms
 * `Timer` finished with its 100000 bytes and no confirmation at all; the same
 * program with a 1 ms `Timer` times out. The grace is what the I/O needed, and
 * its length is a delay, not a priority. **Half a second since Windows' CI
 * runner took longer than the first 100 ms** after a held loop read its next
 * block; `HttpSave`'s held-loop step is what covers it.
 */
static gboolean on_http_guard(gpointer data)
{
    HttpJob *job = data;

    if (bta_deadline_waits(&job->deadline, HTTP_GUARD_CONFIRM_MS)) {
        job->guard = g_timeout_add(BTA_DEADLINE_SLICE_MS, on_http_guard, job);
        return G_SOURCE_REMOVE;
    }
    job->guard = 0;
    job->timed_out = true;
    if (JS_IsObject(job->handle))
        JS_SetPropertyStr(job->ctx, job->handle, "TimedOut", JS_TRUE);
    g_cancellable_cancel(job->cancellable);
    return G_SOURCE_REMOVE;
}

/* Stop by id, Exec mold: never a reusable URL, answers whether live. */
static JSValue http_stop_by_id(JSContext *ctx, JSValueConst func_obj,
                               int argc, JSValueConst *argv, int magic, JSValueConst *func_data)
{
    int32_t id = 0;

    if (JS_ToInt32(ctx, &id, func_data[0]))
        return JS_EXCEPTION;
    for (GList *l = http_jobs; l; l = l->next) {
        HttpJob *job = l->data;

        if (job->id == id) {
            /* Answered already, or never started: nothing left to signal,
             * like signalling a reaped child. */
            if (job->finished || !job->msg)
                return JS_FALSE;
            g_cancellable_cancel(job->cancellable);
            return JS_TRUE;
        }
    }
    return JS_FALSE;
}

/* ------------------------------------------------------- client props */

static JSValue http_client_get_baseurl(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "BaseUrl: not an Http client");
    return JS_NewString(ctx, c->base_url ? c->base_url : "");
}

static JSValue http_client_set_baseurl(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "BaseUrl: not an Http client");
    if (JS_IsNull(v) || JS_IsUndefined(v)) {
        g_free(c->base_url);
        c->base_url = NULL;
        return JS_UNDEFINED;
    }
    const char *s = JS_ToCString(ctx, v);

    if (!s)
        return JS_EXCEPTION;
    if (!s[0]) {
        g_free(c->base_url);
        c->base_url = NULL;
        JS_FreeCString(ctx, s);
        return JS_UNDEFINED;
    }
    g_free(c->base_url);
    c->base_url = g_strdup(s);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue http_client_get_headers(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Headers: not an Http client");
    if (JS_IsUndefined(c->headers))
        return JS_NewObject(ctx);
    return JS_DupValue(ctx, c->headers);
}

static JSValue http_client_set_headers(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Headers: not an Http client");
    if (JS_IsNull(v) || JS_IsUndefined(v)) {
        JS_FreeValue(ctx, c->headers);
        c->headers = JS_UNDEFINED;
        return JS_UNDEFINED;
    }
    if (!JS_IsObject(v) || JS_IsArray(v) || JS_IsFunction(ctx, v))
        return JS_ThrowTypeError(ctx, "Headers must be an object");
    if (!http_headers_put(ctx, v, NULL, "Http.Client"))
        return JS_EXCEPTION;
    JS_FreeValue(ctx, c->headers);
    c->headers = JS_DupValue(ctx, v);
    return JS_UNDEFINED;
}

static JSValue http_client_get_timeout(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Timeout: not an Http client");
    return JS_NewInt32(ctx, c->timeout_ms);
}

static JSValue http_client_set_timeout(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);
    int32_t n = 0;

    if (!c)
        return JS_ThrowTypeError(ctx, "Timeout: not an Http client");
    if (!bta_to_int(ctx, v, "Timeout", &n))
        return JS_EXCEPTION;
    if (n < 0)
        return JS_ThrowRangeError(ctx, "Timeout: %d is negative", n);
    c->timeout_ms = n;
    return JS_UNDEFINED;
}

static JSValue http_client_get_maxsize(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "MaxSize: not an Http client");
    return JS_NewInt64(ctx, (int64_t)c->max_size);
}

static JSValue http_client_set_maxsize(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);
    double          d = 0;

    if (!c)
        return JS_ThrowTypeError(ctx, "MaxSize: not an Http client");
    if (!bta_to_number(ctx, v, "MaxSize", &d))
        return JS_EXCEPTION;
    if (!(d >= 0))
        return JS_ThrowRangeError(ctx, "MaxSize is a number of bytes, 0 or more");
    c->max_size = d >= 9.0e18 ? 0 : (goffset)d;
    return JS_UNDEFINED;
}

static JSValue http_client_get_follow(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "FollowRedirects: not an Http client");
    return JS_NewBool(ctx, c->follow);
}

static JSValue http_client_set_follow(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "FollowRedirects: not an Http client");
    c->follow = JS_ToBool(ctx, v) > 0;
    return JS_UNDEFINED;
}

static JSValue http_client_get_http1(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Http1: not an Http client");
    return JS_NewBool(ctx, c->http1);
}

static JSValue http_client_set_http1(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Http1: not an Http client");
    c->http1 = JS_ToBool(ctx, v) > 0;
    return JS_UNDEFINED;
}

static JSValue http_client_get_language(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Language: not an Http client");
    return JS_NewString(ctx, c->language ? c->language : "");
}

static JSValue http_client_set_language(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);
    const char     *s;

    if (!c)
        return JS_ThrowTypeError(ctx, "Language: not an Http client");
    if (JS_IsNull(v) || JS_IsUndefined(v)) {
        g_free(c->language);
        c->language = NULL;
        http_client_apply_session(c);
        return JS_UNDEFINED;
    }
    s = http_header_cstring(ctx, v, "Http.Client", "Language");
    if (!s)
        return JS_EXCEPTION;
    g_free(c->language);
    c->language = s[0] ? g_strdup(s) : NULL;
    JS_FreeCString(ctx, s);
    http_client_apply_session(c);
    return JS_UNDEFINED;
}

static JSValue http_client_get_proxy(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Proxy: not an Http client");
    if (c->proxy_url)
        return JS_NewString(ctx, c->proxy_url);
    if (c->proxy_off)
        return JS_NULL;
    return JS_NewString(ctx, "default");
}

/* "default" (system), null (direct) or an http(s) URL of our own. */
static bool http_proxy_value(JSContext *ctx, JSValueConst v, const char *who,
                             bool *off, char **url)
{
    const char *s;
    GUri       *uri;
    const char *scheme;

    *off = false;
    *url = NULL;
    /* Absent is the system resolver, like never having said anything. */
    if (JS_IsUndefined(v))
        return true;
    if (JS_IsNull(v)) {
        *off = true;
        return true;
    }
    s = JS_ToCString(ctx, v);
    if (!s)
        return false;
    if (!strcmp(s, "default")) {
        JS_FreeCString(ctx, s);
        return true;
    }
    uri = g_uri_parse(s, G_URI_FLAGS_NONE, NULL);
    scheme = uri ? g_uri_get_scheme(uri) : NULL;
    if (!uri || (strcmp(scheme, "http") && strcmp(scheme, "https"))) {
        if (uri)
            g_uri_unref(uri);
        JS_FreeCString(ctx, s);
        JS_ThrowTypeError(ctx, "%s: Proxy must be \"default\", null, or an http(s) URL", who);
        return false;
    }
    g_uri_unref(uri);
    *url = g_strdup(s);
    JS_FreeCString(ctx, s);
    if (!*url) {
        JS_ThrowPlainError(ctx, "%s: out of memory", who);
        return false;
    }
    return true;
}

static JSValue http_client_set_proxy(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);
    bool            off = false;
    char           *url = NULL;

    if (!c)
        return JS_ThrowTypeError(ctx, "Proxy: not an Http client");
    if (!http_proxy_value(ctx, v, "Proxy", &off, &url))
        return JS_EXCEPTION;
    c->proxy_off = off;
    g_free(c->proxy_url);
    c->proxy_url = url;
    http_client_apply_session(c);
    return JS_UNDEFINED;
}

static JSValue http_client_get_auth(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);
    JSValue          o;

    if (!c)
        return JS_ThrowTypeError(ctx, "Auth: not an Http client");
    /* Nothing, not a pair of empty strings: a client with no credentials
     * reads back the way `Proxy` reads back when it is off, and an empty
     * User is a user whose name is empty. */
    if (!c->auth_user)
        return JS_NULL;
    o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "User", JS_NewString(ctx, c->auth_user));
    JS_SetPropertyStr(ctx, o, "Password",
                      JS_NewString(ctx, c->auth_pass ? c->auth_pass : ""));
    return o;
}

static JSValue http_client_set_auth(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);
    char           *user = NULL;
    char           *pass = NULL;

    if (!c)
        return JS_ThrowTypeError(ctx, "Auth: not an Http client");
    if (!http_parse_auth(ctx, v, "Auth", &user, &pass))
        return JS_EXCEPTION;
    g_free(c->auth_user);
    g_free(c->auth_pass);
    c->auth_user = user;
    c->auth_pass = pass;
    return JS_UNDEFINED;
}

static JSValue http_client_get_user_agent(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "UserAgent: not an Http client");
    return JS_NewString(ctx, c->user_agent ? c->user_agent : "");
}

static JSValue http_client_set_user_agent(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);
    const char     *s;

    if (!c)
        return JS_ThrowTypeError(ctx, "UserAgent: not an Http client");
    if (JS_IsNull(v) || JS_IsUndefined(v)) {
        g_free(c->user_agent);
        c->user_agent = NULL;
        http_client_apply_session(c);
        return JS_UNDEFINED;
    }
    s = http_header_cstring(ctx, v, "Http.Client", "UserAgent");
    if (!s)
        return JS_EXCEPTION;
    g_free(c->user_agent);
    c->user_agent = s[0] ? g_strdup(s) : NULL;
    JS_FreeCString(ctx, s);
    http_client_apply_session(c);
    return JS_UNDEFINED;
}

static const char *http_log_name(int level)
{
    switch (level) {
    case SOUP_LOGGER_LOG_MINIMAL: return "minimal";
    case SOUP_LOGGER_LOG_HEADERS: return "headers";
    case SOUP_LOGGER_LOG_BODY:    return "body";
    default:                      return "none";
    }
}

static bool http_log_value(JSContext *ctx, JSValueConst v, const char *who, int *level)
{
    const char *s;

    if (JS_IsUndefined(v) || JS_IsNull(v)) {
        *level = SOUP_LOGGER_LOG_NONE;
        return true;
    }
    s = JS_ToCString(ctx, v);
    if (!s)
        return false;
    if (!strcmp(s, "none"))         *level = SOUP_LOGGER_LOG_NONE;
    else if (!strcmp(s, "minimal")) *level = SOUP_LOGGER_LOG_MINIMAL;
    else if (!strcmp(s, "headers")) *level = SOUP_LOGGER_LOG_HEADERS;
    else if (!strcmp(s, "body"))    *level = SOUP_LOGGER_LOG_BODY;
    else {
        JS_FreeCString(ctx, s);
        JS_ThrowTypeError(ctx, "%s: Log must be one of \"none\", \"minimal\", \"headers\", \"body\"",
                          who);
        return false;
    }
    JS_FreeCString(ctx, s);
    return true;
}

/*
 * Tls is `{ Ca, Cert }`, `{ Ca }`, `{ Cert }`, `true` (the system store again) or
 * nothing -- the client's own trust, read where it is assigned.
 *
 * **Both files are read here.** A CA path that does not exist is a mistake in a
 * project file, and finding it out when the first request to an internal server
 * fails is worse than finding it out on the next line; the same rule the path
 * conversion and a menu's item labels follow -- a refusal leaves what was there
 * unchanged.
 *
 * **An object with neither key is the system store** rather than an error: that
 * is what a program writes when it wants to be explicit about asking for the
 * default, and refusing it would make `Tls: {}` the one spelling of nothing that
 * throws.
 */
static bool http_tls_parse(JSContext *ctx, JSValueConst v, const char *who,
                           HttpTlsTrust **out)
{
    HttpTlsTrust   *t;
    JSValue         ca, cert, client;
    const char     *cas, *certs, *client_s;
    bool            has_ca, has_cert, has_client;

    *out = NULL;
    if (JS_IsUndefined(v) || JS_IsNull(v))
        return true;
    /* A boolean is the system store, which is what a program building its
     * options conditionally writes when the option is off. */
    if (JS_IsBool(v))
        return true;
    if (!JS_IsObject(v) || JS_IsArray(v) || JS_IsFunction(ctx, v)) {
        JS_ThrowTypeError(ctx, "%s: Tls must be an object with Ca, Cert and "
                               "ClientCert, or nothing", who);
        return false;
    }

    ca     = JS_GetPropertyStr(ctx, v, "Ca");
    cert   = JS_GetPropertyStr(ctx, v, "Cert");
    client = JS_GetPropertyStr(ctx, v, "ClientCert");
    has_ca     = !JS_IsUndefined(ca)     && !JS_IsNull(ca);
    has_cert   = !JS_IsUndefined(cert)   && !JS_IsNull(cert);
    has_client = !JS_IsUndefined(client) && !JS_IsNull(client);
    cas      = has_ca     ? JS_ToCString(ctx, ca)     : NULL;
    certs    = has_cert   ? JS_ToCString(ctx, cert)   : NULL;
    client_s = has_client ? JS_ToCString(ctx, client) : NULL;
    if ((has_ca && !cas) || (has_cert && !certs) || (has_client && !client_s)) {
        /* The conversion refused and named it; this is not ours to add to. */
        JS_FreeValue(ctx, ca);
        JS_FreeValue(ctx, cert);
        JS_FreeValue(ctx, client);
        return false;
    }
    JS_FreeValue(ctx, ca);
    JS_FreeValue(ctx, cert);
    JS_FreeValue(ctx, client);

    if (!cas && !certs && !client_s)
        return true;        /* `{}`: the system store, which is what nothing means */

    t = g_new0(HttpTlsTrust, 1);
    t->refcount = 1;
    if (cas) {
        t->ca = http_tls_cert(ctx, cas, who);
        t->ca_path = g_strdup(cas);
        if (!t->ca) {
            JS_FreeCString(ctx, cas);
            JS_FreeCString(ctx, certs);
            JS_FreeCString(ctx, client_s);
            http_tls_unref(t);
            return false;
        }
    }
    if (certs) {
        t->cert = http_tls_cert(ctx, certs, who);
        t->cert_path = g_strdup(certs);
        if (!t->cert) {
            JS_FreeCString(ctx, cas);
            JS_FreeCString(ctx, certs);
            JS_FreeCString(ctx, client_s);
            http_tls_unref(t);
            return false;
        }
    }
    if (client_s) {
        t->client_cert = http_tls_cert(ctx, client_s, who);
        t->client_cert_path = g_strdup(client_s);
        /* **A client certificate with no key is refused here.** It loads --
         * the certificate half is all g_tls_certificate_new_from_file needs
         * -- and then every handshake the server asks for one in fails with
         * nothing naming the file. */
        if (t->client_cert && !http_tls_has_key(t->client_cert)) {
            bta_throw_text(ctx, "%s: ClientCert '%s' has no private key: the "
                                "certificate and its key go in one PEM",
                           who, client_s);
            g_clear_object(&t->client_cert);
        }
        if (!t->client_cert) {
            JS_FreeCString(ctx, cas);
            JS_FreeCString(ctx, certs);
            JS_FreeCString(ctx, client_s);
            http_tls_unref(t);
            return false;
        }
    }
    JS_FreeCString(ctx, cas);
    JS_FreeCString(ctx, certs);
    JS_FreeCString(ctx, client_s);
    *out = t;
    return true;
}

static JSValue http_client_get_tls(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);
    JSValue         out;

    if (!c)
        return JS_ThrowTypeError(ctx, "Tls: not an Http client");
    if (!c->tls)
        return JS_NULL;

    out = JS_NewObject(ctx);
    if (c->tls->ca_path)
        JS_SetPropertyStr(ctx, out, "Ca", JS_NewString(ctx, c->tls->ca_path));
    if (c->tls->cert_path)
        JS_SetPropertyStr(ctx, out, "Cert", JS_NewString(ctx, c->tls->cert_path));
    if (c->tls->client_cert_path)
        JS_SetPropertyStr(ctx, out, "ClientCert",
                          JS_NewString(ctx, c->tls->client_cert_path));
    return out;
}

/*
 * **A connection kept open was accepted by the trust of its day.** The pool
 * hands it to the next request with no handshake, so a client whose `Tls` was
 * taken away or changed still reached the server the old one accepted. The
 * async session is replaced: what is in flight holds its own reference and
 * ends on the old one. The blocking session needs none of this, a Wait never
 * borrowing a connection.
 *
 * The jar leaves the old session first -- one instance on two sessions
 * corrupts the heap -- so a reply still in flight sets no cookie.
 */
static void http_client_drop_pool(HttpClientData *c)
{
    SoupSession *old = c->sess;

    if (!old)
        return;
    c->sess = http_session_new(c->max_conns, c->max_per_host, c->socket_path);
    soup_session_remove_feature_by_type(old, SOUP_TYPE_COOKIE_JAR);
    http_client_apply_session(c);
    g_object_unref(old);
}

static JSValue http_client_set_tls(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);
    HttpTlsTrust   *t = NULL;

    if (!c)
        return JS_ThrowTypeError(ctx, "Tls: not an Http client");
    if (!http_tls_parse(ctx, v, "Tls", &t))
        return JS_EXCEPTION;

    /* Built before the old one goes, so a refused file leaves the client's trust
     * exactly as it was. */
    if (!c->tls && !t)
        return JS_UNDEFINED;
    http_tls_unref(c->tls);
    c->tls = t;
    http_client_drop_pool(c);
    return JS_UNDEFINED;
}

/*
 * `SoupMessage::accept-certificate`: what the client was told to trust, asked
 * about the certificate the server actually presented.
 *
 * **The signal only fires when the certificate is unacceptable**, which is what
 * makes this cheap and safe: a server whose certificate the system store already
 * trusts never reaches here, so a client with a `Tls` set behaves exactly as one
 * without it until the store and this disagree. Nothing is connected at all when
 * the client asked for nothing, so the road a program that never mentions TLS
 * takes is byte for byte the one it took before this existed.
 *
 * **`Cert` is checked before `Ca`, and both are checked.** A pinned certificate
 * is the stronger statement, so a match wins even when the chain would not
 * verify; a `Ca` on its own is checked only when nothing pinned matched, so
 * naming both does not make the pin an OR with the issuer. Either accepts.
 *
 * **The host is checked, and that is half of what `Ca` means.** GLib's
 * `g_tls_certificate_verify` does the whole job -- it reports `BAD_IDENTITY` for
 * a certificate that does not carry the name we dialled, measured, which is the
 * check that keeps pinning from being "accept anything signed by this".
 *
 * **Returning `FALSE` is soup's own answer**: it propagates and the request
 * fails with the errors the handshake had, which is what the same request does
 * with no `Tls` at all. Nothing here widens what is accepted without a file the
 * program named.
 */
static gboolean http_on_accept_certificate(SoupMessage *msg, GTlsCertificate *peer,
                                           GTlsCertificateFlags errors, gpointer data)
{
    HttpTlsTrust       *t    = data;
    GUri               *uri;
    const char         *host;
    GSocketConnectable *identity;
    int                 port;

    (void)errors;
    if (!t || !peer)
        return FALSE;

    if (t->cert && g_tls_certificate_is_same(peer, t->cert))
        return TRUE;

    if (!t->ca)
        return FALSE;

    /* **Borrowed**: `soup_message_get_uri` is transfer-none, the message keeps
     * its URI. Unreffing it here freed the message's own `GUri` while soup was
     * still using it -- the `G_BOX_MAGIC` critical and the "unaligned tcache
     * chunk" abort, one handshake later, that was taken for a second
     * handshake being unsafe. `g_network_address_new` copies the host. */
    uri  = soup_message_get_uri(msg);
    host = uri ? g_uri_get_host(uri) : NULL;
    if (!host)
        return FALSE;       /* no host to check a name against: refuse */
    port = g_uri_get_port(uri);

    identity = G_SOCKET_CONNECTABLE(g_network_address_new(host, port > 0 ? port : 443));
    GTlsCertificateFlags left = g_tls_certificate_verify(peer, identity, t->ca);

    g_object_unref(identity);
    return left == 0;
}

/* What to attach to a message: nothing when the client asked for nothing, and
 * otherwise the signals with a reference on the trust. Both roads call this --
 * the async one and the Wait -- because a TLS client with the trust on one road
 * and not the other is the bug this shape exists to make impossible. */
static void http_tls_closure_free(gpointer data, GClosure *closure)
{
    (void)closure;
    http_tls_unref(data);
}

/*
 * **A connection accepted by this client's own trust is never resumed.**
 * glib-networking keeps the TLS sessions of a process in one cache keyed by the
 * server, and a resumed handshake presents no certificate, so nothing is
 * verified and `accept-certificate` never fires. Without this, a server one
 * client accepted with its `Ca` or `Cert` was then reachable by **every other
 * client in the process**, a bare `Http.Client()` included -- measured against
 * an external server, and gone against one that issues no session tickets.
 * The property is glib-networking's (2.72 and later) and is not in GIO's
 * headers, so it is looked up before it is set; a backend without it keeps
 * its own behaviour.
 */
static void http_tls_event(SoupMessage *msg, GSocketClientEvent event,
                           GIOStream *conn, gpointer data)
{
    HttpTlsTrust *t = data;

    (void)msg;
    if (event != G_SOCKET_CLIENT_TLS_HANDSHAKING || !G_IS_TLS_CLIENT_CONNECTION(conn))
        return;
    /* A client certificate is presented before the handshake starts; the
     * server asks for it (or requires it) in its CertificateRequest. */
    if (t && t->client_cert)
        g_tls_connection_set_certificate(G_TLS_CONNECTION(conn), t->client_cert);
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(conn), "session-resumption-enabled"))
        g_object_set(conn, "session-resumption-enabled", FALSE, NULL);
}

static void http_tls_arm(SoupMessage *msg, HttpTlsTrust *t)
{
    if (!msg || !t)
        return;
    g_signal_connect_data(msg, "accept-certificate",
                          G_CALLBACK(http_on_accept_certificate), http_tls_ref(t),
                          http_tls_closure_free, 0);
    g_signal_connect_data(msg, "network-event", G_CALLBACK(http_tls_event),
                          http_tls_ref(t), http_tls_closure_free, 0);
}

static JSValue http_client_get_log(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Log: not an Http client");
    return JS_NewString(ctx, http_log_name(c->log_level));
}

static JSValue http_client_set_log(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);
    int             level = SOUP_LOGGER_LOG_NONE;

    if (!c)
        return JS_ThrowTypeError(ctx, "Log: not an Http client");
    if (!http_log_value(ctx, v, "Log", &level))
        return JS_EXCEPTION;
    c->log_level = level;
    http_client_apply_session(c);
    return JS_UNDEFINED;
}

static JSValue http_client_get_idle(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "IdleTimeout: not an Http client");
    return JS_NewInt32(ctx, c->idle_ms);
}

static JSValue http_client_set_idle(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);
    int32_t n = 0;

    if (!c)
        return JS_ThrowTypeError(ctx, "IdleTimeout: not an Http client");
    if (!bta_to_int(ctx, v, "IdleTimeout", &n))
        return JS_EXCEPTION;
    if (n < 0)
        return JS_ThrowRangeError(ctx, "IdleTimeout: %d is negative", n);
    c->idle_ms = n;
    http_client_apply_session(c);
    return JS_UNDEFINED;
}

static JSValue http_client_get_maxconns(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "MaxConns: not an Http client");
    return JS_NewInt32(ctx, c->max_conns);
}

static JSValue http_client_get_maxperhost(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "MaxPerHost: not an Http client");
    return JS_NewInt32(ctx, c->max_per_host);
}

/* Constructor-only, like soup's own: assigning later throws rather than
 * pretending to retune sessions that cannot be retuned. */
static JSValue http_client_set_const(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "not an Http client");
    return JS_ThrowTypeError(ctx, "MaxConns, MaxPerHost and SocketPath are "
                                  "constructor-only");
}

static JSValue http_client_get_socketpath(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "SocketPath: not an Http client");
    return JS_NewString(ctx, c->socket_path ? c->socket_path : "");
}

static JSValue http_client_get_cookies(JSContext *ctx, JSValueConst this_val)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Cookies: not an Http client");
    return JS_NewBool(ctx, c->cookies);
}

static JSValue http_client_set_cookies(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpClientData *c = http_client_data(this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Cookies: not an Http client");
    c->cookies = JS_ToBool(ctx, v) > 0;
    http_client_apply_session(c);
    return JS_UNDEFINED;
}

static int http_uri_port(GUri *uri)
{
    int port = g_uri_get_port(uri);

    return port > 0 ? port : !g_strcmp0(g_uri_get_scheme(uri), "https") ? 443 : 80;
}

/*
 * **A `Cookie` the program wrote is for the server it wrote it to.** libsoup
 * drops `Authorization` when a redirect leaves for another host or port and
 * leaves this one on, though both are the session (RFC 9110, 15.4). Dropped for
 * another host, for another port, and from `https` to `http` whatever the host;
 * kept from `http` to `https` on the ports of each, which is the same server
 * asking to be spoken to properly. A jar's cookies are not this: soup writes
 * them again for each hop, after this has run.
 */
static void http_on_restarted(SoupMessage *msg, gpointer data)
{
    GUri *from = data, *to = soup_message_get_uri(msg);
    bool  was, now;

    if (!to)
        return;
    was = !g_strcmp0(g_uri_get_scheme(from), "https");
    now = !g_strcmp0(g_uri_get_scheme(to), "https");
    if (!g_ascii_strcasecmp(g_uri_get_host(from), g_uri_get_host(to)) && !(was && !now) &&
        (http_uri_port(from) == http_uri_port(to) ||
         (!was && now && http_uri_port(from) == 80 && http_uri_port(to) == 443)))
        return;
    soup_message_headers_remove(soup_message_get_request_headers(msg), "Cookie");
}

static void http_uri_closure_free(gpointer data, GClosure *closure)
{
    (void)closure;
    g_uri_unref(data);
}

static void http_guard_cookie(SoupMessage *msg)
{
    if (soup_message_headers_get_list(soup_message_get_request_headers(msg), "Cookie"))
        g_signal_connect_data(msg, "restarted", G_CALLBACK(http_on_restarted),
                              g_uri_ref(soup_message_get_uri(msg)),
                              http_uri_closure_free, 0);
}

/* ------------------------------------------------------- building */

/* The message both spellings send, built once. Everything about a request
 * except who is told about the answer lives here: the URL joined and
 * queried, the credentials, the body and its type, the headers and which of
 * them wins. It was written twice -- once per spelling -- and the copies
 * drifted the way copies do: a key added to one option list and not the
 * other sent a request's options out as its body.
 *
 * Answers false with an exception pending. On true, `*out_msg` is a message
 * to unref and `*out_url` the URL it went to, kept because the error text
 * names it. `fresh` is the blocking caller's: a Wait borrows no pooled
 * connection, since one made under an earlier call's private context is not
 * dispatchable from this one's. */
static bool http_build(JSContext *ctx, HttpClientData *c, const char *method,
                       const char *url, JSValueConst body, JSValueConst opts,
                       const char *who, bool fresh,
                       SoupMessage **out_msg, char **out_url)
{
    *out_msg = NULL;
    *out_url = NULL;

    /* `Cancellable` is an argument and not an option, and the sentence that
     * says so is this one's, before the list that does not name it. */
    if (!bta_cancellable_not_option(ctx, opts, who))
        return false;
    if (!bta_options_refuse_who(ctx, opts, who))
        return false;

    char *joined = http_resolve_url(c, url);
    char *full = http_with_query(ctx, joined, opts);

    g_free(joined);
    if (!full)
        return false;   /* the builder named what it refused */
    /* Relative with no BaseUrl is refused where it is asked. */
    if (!http_is_absolute(full) && (!c || !c->base_url || !c->base_url[0])) {
        JS_ThrowTypeError(ctx, "%s: '%s' is not absolute and no BaseUrl was set", who, full);
        g_free(full);
        return false;
    }

    /* A Query that is not an object would be silently dropped by the builder
     * below -- a request going out without the query it was asked for, and
     * nothing saying so. */
    if (JS_IsObject(opts)) {
        JSValue qv = JS_GetPropertyStr(ctx, opts, "Query");
        bool    bad = !JS_IsUndefined(qv) && !JS_IsNull(qv) &&
                      (!JS_IsObject(qv) || JS_IsArray(qv) || JS_IsFunction(ctx, qv));

        JS_FreeValue(ctx, qv);
        if (bad) {
            g_free(full);
            JS_ThrowTypeError(ctx, "%s: Query must be an object", who);
            return false;
        }
    }

    char *auth_user = NULL;
    char *auth_pass = NULL;

    if (!http_resolve_auth(ctx, c, opts, who, &auth_user, &auth_pass)) {
        g_free(full);
        return false;
    }

    /* The body, if any: an explicit one, else Body inside opts. A Multipart
     * builds the message instead of filling it. */
    JSValue      eff_opts_body = JS_UNDEFINED;
    JSValueConst eff_body = body;

    if (JS_IsUndefined(eff_body) && JS_IsObject(opts)) {
        eff_opts_body = JS_GetPropertyStr(ctx, opts, "Body");
        if (!JS_IsUndefined(eff_opts_body) && !JS_IsNull(eff_opts_body))
            eff_body = eff_opts_body;
    }
    bool is_mp = http_is_multipart(eff_body);

    /* opts.ContentType never reaches a header on this road (the body block
     * below is skipped), so without this it would be silently ignored. */
    if (is_mp && JS_IsObject(opts)) {
        JSValue ctv = JS_GetPropertyStr(ctx, opts, "ContentType");
        bool    named = !JS_IsUndefined(ctv) && !JS_IsNull(ctv);

        JS_FreeValue(ctx, ctv);
        if (named) {
            JS_FreeValue(ctx, eff_opts_body);
            g_free(full);
            g_free(auth_user);
            g_free(auth_pass);
            JS_ThrowTypeError(ctx, "%s: a multipart sets its own Content-Type", who);
            return false;
        }
    }

    SoupMessage *msg;

    if (is_mp) {
        /* The framing is serialized into the message here, so the upload
         * stays ours: one Multipart posts twice, and the finalizer still
         * frees it. The constructor always posts; the verb is the caller's. */
        msg = soup_message_new_from_multipart(full, http_multipart_data(eff_body)->mp);
        if (msg)
            soup_message_set_method(msg, method);
    } else {
        msg = soup_message_new(method, full);
    }
    if (!msg) {
        JS_ThrowTypeError(ctx, "%s: cannot make a request for '%s'", who, url);
        g_free(full);
        g_free(auth_user);
        g_free(auth_pass);
        JS_FreeValue(ctx, eff_opts_body);
        return false;
    }

    bool present = false;

    if (!http_bool_opt(ctx, opts, "FollowRedirects", c ? c->follow : true, &present))
        soup_message_add_flags(msg, SOUP_MESSAGE_NO_REDIRECT);
    /*
     * **HTTP/1.1 when asked, for this request.**  Over HTTP/2 libsoup sees a
     * cancel only when the stream next has traffic (docs/agents/network.md),
     * so `Stop`, a `Timeout` and a `Cancellable` end a flight late -- or, on a
     * server that never answers, never.  Not forced: HTTP/2 is what most
     * servers offer and what the rest of a program wants.  This is the
     * per-request answer `SOUP_FORCE_HTTP1` gave only for the whole process.
     */
    if (http_bool_opt(ctx, opts, "Http1", c ? c->http1 : false, NULL)) {
#if SOUP_CHECK_VERSION(3, 4, 0)
        soup_message_set_force_http1(msg, TRUE);
#else
        /* libsoup before 3.4 has no per-message switch, and asking for one
         * must not quietly be HTTP/2 after all: the process-wide variable is
         * the road that remains, and the sentence names it. */
        JS_ThrowPlainError(ctx, "%s: Http1 needs libsoup 3.4 or newer -- "
                                "set SOUP_FORCE_HTTP1 before the first request "
                                "instead", who);
        g_object_unref(msg);
        g_free(full);
        g_free(auth_user);
        g_free(auth_pass);
        JS_FreeValue(ctx, eff_opts_body);
        return false;
#endif
    }
    if (fresh)
        soup_message_add_flags(msg, SOUP_MESSAGE_NEW_CONNECTION);

    http_apply_auth(msg, auth_user, auth_pass);
    g_free(auth_user);
    g_free(auth_pass);

    if (!http_apply_headers(ctx, msg, c, opts, who)) {
        g_object_unref(msg);
        g_free(full);
        JS_FreeValue(ctx, eff_opts_body);
        return false;
    }

    http_guard_cookie(msg);

    char *declared_ct = http_declared_type(soup_message_get_request_headers(msg));

    if (is_mp) {
        /* The boundary is soup's: a Content-Type of our own anywhere --
         * opts, client defaults, an explicit header -- would break the
         * framing, so one that is not soup's is refused rather than sent. */
        const char *mct = soup_message_headers_get_content_type(
            soup_message_get_request_headers(msg), NULL);

        if (!mct || strncmp(mct, "multipart/", 10)) {
            g_object_unref(msg);
            g_free(full);
            g_free(declared_ct);
            JS_FreeValue(ctx, eff_opts_body);
            JS_ThrowTypeError(ctx, "%s: a multipart sets its own Content-Type", who);
            return false;
        }
    }

    const char *ctype = NULL;
    char       *ctype_free = NULL;
    GBytes     *b = NULL;

    if (!is_mp && !JS_IsUndefined(eff_body) &&
        !http_body_bytes(ctx, eff_body, opts, &ctype, &ctype_free, who, &b)) {
        g_object_unref(msg);
        g_free(full);
        g_free(ctype_free);
        g_free(declared_ct);
        JS_FreeValue(ctx, eff_opts_body);
        return false;
    }
    if (b) {
        soup_message_set_request_body_from_bytes(msg, ctype ? ctype : "application/octet-stream", b);
        g_bytes_unref(b);
        /* opts.ContentType asked for this one by name; a header did too, and
         * that one is the more specific of the two. */
        if (!ctype_free)
            http_keep_declared_type(soup_message_get_request_headers(msg), declared_ct);
    }
    g_free(ctype_free);
    g_free(declared_ct);
    JS_FreeValue(ctx, eff_opts_body);

    *out_msg = msg;
    *out_url = full;
    return true;
}

/* ------------------------------------------------------- core start */

/* Shared request starter for async. Returns the handle or exception. */
static JSValue http_start(JSContext *ctx, HttpClientData *c, SoupSession *sess,
                          const char *method, const char *url,
                          JSValueConst body, JSValueConst opts,
                          JSValueConst on_line,
                          JSValueConst on_done, JSValueConst on_error,
                          const char *who)
{
    SoupMessage *msg;
    char        *full;
    bool         streaming = JS_IsFunction(ctx, on_line);

    if (!streaming && !JS_IsFunction(ctx, on_done) && !JS_IsFunction(ctx, on_error))
        return JS_ThrowTypeError(ctx, "%s: a callback is required: http is async", who);

    char   *save_path = NULL;
    JSValue progress  = JS_UNDEFINED;

    if (!http_save_opts(ctx, opts, method, streaming, who, &save_path, &progress))
        return JS_EXCEPTION;
    if (!http_build(ctx, c, method, url, body, opts, who, false, &msg, &full)) {
        g_free(save_path);
        JS_FreeValue(ctx, progress);
        return JS_EXCEPTION;
    }

    HttpJob *job = g_new0(HttpJob, 1);

    job->ctx = ctx;
    job->save_path = save_path;
    job->on_progress = progress;          /* taken */
    job->on_line = JS_DupValue(ctx, on_line);
    job->on_done = JS_DupValue(ctx, on_done);
    job->on_error = JS_DupValue(ctx, on_error);
    job->sess = sess ? g_object_ref(sess) : NULL;
    job->msg = g_object_ref(msg);
    job->cancellable = g_cancellable_new();
    job->id = http_next_id++;
    job->who = g_strdup(who);
    job->url = full; /* kept for the error text */
    /* What this flight trusts, taken now: the client that named it may be gone
     * by the time the handshake is even attempted. */
    job->tls = http_tls_ref(c ? c->tls : NULL);
    http_tls_arm(msg, job->tls);
    g_object_unref(msg);

    http_jobs = g_list_prepend(http_jobs, job);

    JSValue idv = JS_NewInt32(ctx, job->id);
    JSValue handle = JS_NewObject(ctx);

    JS_SetPropertyStr(ctx, handle, "Running", JS_TRUE);
    JS_SetPropertyStr(ctx, handle, "TimedOut", JS_FALSE);
    JS_SetPropertyStr(ctx, handle, "Url", JS_NewString(ctx, job->url));
    JS_SetPropertyStr(ctx, handle, "Method", JS_NewString(ctx, method));
    JS_SetPropertyStr(ctx, handle, "Stop",
                      JS_NewCFunctionData(ctx, http_stop_by_id, 0, 0, 1, &idv));
    JS_FreeValue(ctx, idv);
    job->handle = JS_DupValue(ctx, handle);

    int timeout = 0;

    if (!http_int_opt(ctx, opts, "Timeout", c ? c->timeout_ms : 0, &timeout)) {
        JS_FreeValue(ctx, handle);
        http_job_free(job);
        return JS_EXCEPTION;
    }
    if (timeout < 0) {
        JS_FreeValue(ctx, handle);
        http_job_free(job);
        return JS_ThrowRangeError(ctx, "%s: Timeout %d is negative", who, timeout);
    }
    /* A download's Timeout is the silence it is allowed (`http_job_rearm`);
     * everything else's is its whole length. */
    if (job->save_path) {
        job->guard_ms = timeout;
        http_job_rearm(job);
    } else if (timeout > 0) {
        job->guard = g_timeout_add((guint)timeout, on_http_guard, job);
    }

    if (!http_max_opt(ctx, opts, c ? c->max_size : HTTP_MAX_SIZE_DEFAULT, who,
                      &job->max_size)) {
        JS_FreeValue(ctx, handle);
        http_job_free(job);
        return JS_EXCEPTION;
    }

    /* Every road sends and then reads what it was answered with as it decides:
     * a stream line by line, a download into its file, anything else into
     * `Body` up to `MaxSize`. Redirects, auth, cookies, the logger and the
     * multipart bodies are `http_build`'s, the same for all three. */
    GAsyncReadyCallback headers = streaming       ? on_http_stream_headers
                                : job->save_path  ? on_http_save_headers
                                                  : on_http_body_headers;

    soup_session_send_async(job->sess, job->msg, G_PRIORITY_DEFAULT,
                            job->cancellable, headers, job);
    return handle;
}

/*
 * Split (url, [body], [options], onDone, [onError]) for Request/Get/Post -- and
 * (url, [body], [options], onLine, [onDone], [onError]) when `stream` is set, one
 * callback further along. One splitter and not two, so that the
 * body-or-options rule, the Multipart refusal and the too-many-arguments
 * answer cannot drift between `Stream` and `Post`.
 */
static JSValue http_call(JSContext *ctx, HttpClientData *c, SoupSession *sess,
                         const char *method, bool takes_body, bool stream,
                         int argc, JSValueConst *argv, const char *who)
{
    int at = 0;
    const char *url = NULL;
    char       *url_free = NULL;
    JSValueConst body = JS_UNDEFINED;
    JSValueConst opts = JS_UNDEFINED;
    JSValueConst on_line = JS_UNDEFINED;
    JSValueConst on_done = JS_UNDEFINED;
    JSValueConst on_error = JS_UNDEFINED;

    if (argc < 1)
        return JS_ThrowTypeError(ctx, stream
            ? "%s(url, [body], [options], onLine, [onDone], [onError]): needs a URL"
            : "%s(url, [body], [options], onDone, [onError]): needs a URL", who);
    {
        const char *s = JS_ToCString(ctx, argv[0]);

        if (!s)
            return JS_EXCEPTION;
        url_free = g_strdup(s);
        JS_FreeCString(ctx, s);
        if (!url_free)
            return JS_ThrowPlainError(ctx, "%s: out of memory", who);
    }
    url = url_free;
    at = 1;

    /* A Multipart is a body, so where no body goes it cannot be options. */
    if (!takes_body && at < argc && http_is_multipart(argv[at])) {
        g_free(url_free);
        return JS_ThrowTypeError(ctx, "%s carries no body", who);
    }

    if (takes_body && at < argc && !JS_IsFunction(ctx, argv[at])) {
        /* Ambiguous: a plain object could be a JSON body or opts. If it
         * names an opts key it is opts, else it is the body. */
        if (JS_IsObject(argv[at]) && !JS_IsArray(argv[at])) {
            if (http_looks_like_opts(ctx, argv[at]))
                opts = argv[at++];
            else
                body = argv[at++];
        } else {
            body = argv[at++];
        }
    }

    if (at < argc && (JS_IsUndefined(argv[at]) || JS_IsNull(argv[at]))) {
        /* An explicit nothing where opts would go: forgiven, like Exec.Wait. */
        at++;
    } else if (at < argc && JS_IsObject(argv[at]) && !JS_IsFunction(ctx, argv[at]) &&
        !JS_IsArray(argv[at])) {
        opts = argv[at++];
    }
    /* The streamed spelling puts the per-line callback first, and the two
     * that every verb has shift one along behind it. */
    if (stream) {
        if (at < argc && (JS_IsUndefined(argv[at]) || JS_IsNull(argv[at])))
            at++;
        else if (at < argc && JS_IsFunction(ctx, argv[at]))
            on_line = argv[at++];
    }
    if (at < argc && (JS_IsUndefined(argv[at]) || JS_IsNull(argv[at])))
        at++;
    else if (at < argc && JS_IsFunction(ctx, argv[at]))
        on_done = argv[at++];
    if (at < argc && (JS_IsUndefined(argv[at]) || JS_IsNull(argv[at])))
        at++;
    else if (at < argc && JS_IsFunction(ctx, argv[at]))
        on_error = argv[at++];

    if (at < argc) {
        g_free(url_free);
        return JS_ThrowTypeError(ctx, "%s: too many arguments", who);
    }
    if (stream && !JS_IsFunction(ctx, on_line)) {
        g_free(url_free);
        return JS_ThrowTypeError(ctx,
            "%s(method, url, [body], [options], onLine, [onDone], [onError]): "
            "the line callback is what streaming is for", who);
    }

    JSValue r = http_start(ctx, c, sess, method, url, body, opts,
                           on_line, on_done, on_error, who);

    g_free(url_free);
    return r;
}

/* The verbs a request may name. `Request` and `RequestWait` both take one as
 * text, so both ask here: a spelling refused in one and passed straight to
 * soup in the other is the same call answering two ways. Returns the upper
 * case name to free, or NULL with an exception pending. */
static char *http_verb_arg(JSContext *ctx, JSValueConst v, const char *who)
{
    const char *m = JS_ToCString(ctx, v);
    char       *method;

    if (!m)
        return NULL;
    method = g_ascii_strup(m, -1);
    JS_FreeCString(ctx, m);
    if (strcmp(method, "GET") && strcmp(method, "POST") && strcmp(method, "PUT") &&
        strcmp(method, "PATCH") && strcmp(method, "DELETE") && strcmp(method, "HEAD")) {
        JS_ThrowTypeError(ctx, "%s: '%s' is not one of GET, POST, PUT, PATCH, DELETE, HEAD",
                          who, method);
        g_free(method);
        return NULL;
    }
    return method;
}

static HttpClientData *http_client_or_null(JSContext *ctx, JSValueConst this_val)
{
    if (JS_IsObject(this_val))
        return http_client_data(this_val);
    return NULL;
}

/* Client methods: this is the client. */
static JSValue http_client_request(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    HttpClientData *c = http_client_or_null(ctx, this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Request: not an Http client");
    if (argc < 1)
        return JS_ThrowTypeError(ctx,
            "Request(method, url, [body], [options], onDone, [onError]): needs a method");
    char *method = http_verb_arg(ctx, argv[0], "Http.Request");

    if (!method)
        return JS_EXCEPTION;
    /* Shift method off and delegate. */
    JSValue r = http_call(ctx, c, c->sess, method, true, false, argc - 1, argv + 1, "Http.Request");

    g_free(method);
    return r;
}

/* The streamed twin of Request, and method-first for the same reason: a POST
 * whose answer arrives in pieces is how a completions endpoint talks, and one
 * name covers it rather than a Stream per verb. */
static JSValue http_client_stream(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    HttpClientData *c = http_client_or_null(ctx, this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Stream: not an Http client");
    if (argc < 1)
        return JS_ThrowTypeError(ctx,
            "Stream(method, url, [body], [options], onLine, [onDone], [onError]): "
            "needs a method");
    char *method = http_verb_arg(ctx, argv[0], "Http.Stream");

    if (!method)
        return JS_EXCEPTION;

    JSValue r = http_call(ctx, c, c->sess, method, true, true,
                          argc - 1, argv + 1, "Http.Stream");

    g_free(method);
    return r;
}

static JSValue http_client_get(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    HttpClientData *c = http_client_or_null(ctx, this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Get: not an Http client");
    return http_call(ctx, c, c->sess, "GET", false, false, argc, argv, "Http.Get");
}

static JSValue http_client_post(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    HttpClientData *c = http_client_or_null(ctx, this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "Post: not an Http client");
    return http_call(ctx, c, c->sess, "POST", true, false, argc, argv, "Http.Post");
}

/* ------------------------------------------------------- sync Wait */

typedef struct {
    bool         done;
    GBytes      *bytes;
    GError      *err;
    SoupMessage *msg;
    /* `SaveTo`: the body as a stream once the headers are in, the chain
     * writing it, and how it ended. */
    GInputStream *in;
    bool          saving;
    bool          save_done;
    bool          save_local;
    goffset       saved_len;
    JSContext    *ctx;
    JSValue       progress;
    /* The guard, kept here so a download can arm it again on every block:
     * its Timeout is the silence it is allowed, not its length. */
    GMainContext *priv;
    GSource      *guard;
    int           timeout;
    bool          late;
} HttpWaitState;

static void on_http_wait_sent(GObject *src, GAsyncResult *res, gpointer data)
{
    HttpWaitState *w = data;

    w->in   = soup_session_send_finish(SOUP_SESSION(src), res, &w->err);
    w->done = true;
}

/* A blocking answer read whole into `Body`, up to `MaxSize`. */
static void on_http_wait_body_end(HttpSave *s, GError *err, bool local, gpointer data)
{
    HttpWaitState *w = data;

    (void)local;
    w->save_done = true;
    if (err) {
        w->err = g_error_copy(err);
        return;
    }
    w->bytes = g_byte_array_free_to_bytes(s->mem);
    s->mem   = NULL;
}

static gboolean on_http_wait_late(gpointer data)
{
    bool *late = data;

    *late = true;
    return G_SOURCE_REMOVE;
}

static void http_wait_disarm(HttpWaitState *w)
{
    if (w->guard) {
        g_source_destroy(w->guard);
        g_source_unref(w->guard);
        w->guard = NULL;
    }
}

static void http_wait_arm(HttpWaitState *w)
{
    http_wait_disarm(w);
    if (w->timeout <= 0)
        return;
    w->guard = g_timeout_source_new((guint)w->timeout);
    g_source_set_callback(w->guard, on_http_wait_late, &w->late, NULL);
    g_source_attach(w->guard, w->priv);
}

/* Every block of a blocking download: the guard again, and `Progress` --
 * called on this thread, inside the wait, which in a task is where
 * `this.Report` hands it to the window. */
static void on_http_wait_save_tick(HttpSave *s, bool report, gpointer data)
{
    HttpWaitState *w = data;

    if (s->over)
        http_wait_disarm(w);
    else if (w->saving)
        http_wait_arm(w);
    if (!report || !JS_IsFunction(w->ctx, w->progress))
        return;

    JSValue argv[2] = { JS_NewInt64(w->ctx, (int64_t)s->received),
                        JS_NewInt64(w->ctx, (int64_t)s->total) };
    JSValue r = JS_Call(w->ctx, w->progress, JS_UNDEFINED, 2, (JSValueConst *)argv);

    if (JS_IsException(r))
        bta_dump_error(w->ctx);
    JS_FreeValue(w->ctx, r);
}

static void on_http_wait_save_end(HttpSave *s, GError *err, bool local, gpointer data)
{
    HttpWaitState *w = data;

    /* What arrived since the last report, as `on_http_save_end` says it. */
    if (s->received != s->said && JS_IsFunction(w->ctx, w->progress)) {
        JSValue argv[2] = { JS_NewInt64(w->ctx, (int64_t)s->received),
                            JS_NewInt64(w->ctx, (int64_t)s->total) };
        JSValue r = JS_Call(w->ctx, w->progress, JS_UNDEFINED, 2, (JSValueConst *)argv);

        s->said = s->received;
        if (JS_IsException(r))
            bta_dump_error(w->ctx);
        JS_FreeValue(w->ctx, r);
    }

    w->save_done  = true;
    w->saved_len  = s->received;
    w->save_local = local;
    if (err)
        w->err = g_error_copy(err);
}

/* Blocking sibling: the same message, sent with nobody to call back. */
static JSValue http_wait(JSContext *ctx, HttpClientData *c, SoupSession *sess,
                         const char *method, const char *url,
                         JSValueConst body, JSValueConst opts,
                         GCancellable *opt_cancel, const char *who)
{
    SoupMessage *msg;
    char        *full;
    char        *save_path = NULL;
    JSValue      progress  = JS_UNDEFINED;

    if (!http_save_opts(ctx, opts, method, false, who, &save_path, &progress))
        return JS_EXCEPTION;

    /* Fresh connection: a Wait borrows no pooled one, since one made under an
     * earlier call's private context is not dispatchable from this one's, and
     * a reused TLS connection wedges past the guard instead of answering. */
    if (!http_build(ctx, c, method, url, body, opts, who, true, &msg, &full)) {
        g_free(save_path);
        JS_FreeValue(ctx, progress);
        return JS_EXCEPTION;
    }
    g_free(full);

    /* The same trust the async road gets, held here for the length of the
     * flight: a Wait has no job to carry it, and the signal lives on the
     * message, which is gone by the time this returns. */
    HttpTlsTrust *tls = http_tls_ref(c ? c->tls : NULL);

    http_tls_arm(msg, tls);

    int timeout = 0;

    /*
     * **A blocking call with no `Timeout` gives up after half a minute.** A
     * freeze that never ends used to be the default here -- the same defect
     * `Exec.Wait` had -- and `{ Timeout: 0 }` is the explicit *wait forever*.
     * The client's own `Timeout` still speaks when it is not zero; the
     * callback spellings are untouched, since nothing there is frozen.
     */
    if (!http_int_opt(ctx, opts, "Timeout",
                      c && c->timeout_ms ? c->timeout_ms : BTA_WAIT_DEFAULT,
                      &timeout)) {
        g_object_unref(msg);
        http_tls_unref(tls);
        g_free(save_path);
        JS_FreeValue(ctx, progress);
        return JS_EXCEPTION;
    }
    if (timeout < 0) {
        g_object_unref(msg);
        http_tls_unref(tls);
        g_free(save_path);
        JS_FreeValue(ctx, progress);
        return JS_ThrowRangeError(ctx, "%s: Timeout %d is negative", who, timeout);
    }

    goffset max_size = 0;

    if (!bta_cancellable_not_option(ctx, opts, who) ||
        !http_max_opt(ctx, opts, c ? c->max_size : HTTP_MAX_SIZE_DEFAULT, who,
                      &max_size)) {
        g_object_unref(msg);
        http_tls_unref(tls);
        g_free(save_path);
        JS_FreeValue(ctx, progress);
        return JS_EXCEPTION;
    }

    /* A context of this call's own: iterating the default one would run the
     * application's handlers inside the wait (DoEvents). Pushed before the
     * send -- the task takes the thread-default when it is made. */
    GMainContext *priv = g_main_context_new();

    g_main_context_push_thread_default(priv);

    GCancellable *canc        = g_cancellable_new();
    /* A local one, linked to the caller's and to the task's *end now*: the
     * operation's own Timeout must not cancel either for the next call. */
    GCancellable *hard        = bta_task_hard_cancellable(ctx);
    gulong        opt_link    = bta_cancellable_link(opt_cancel, canc);
    gulong        hard_link   = bta_cancellable_link(hard, canc);
    HttpWaitState w = { 0 };
    bool jar_borrowed = false;

    w.ctx      = ctx;
    w.progress = progress;
    w.priv     = priv;
    w.timeout  = timeout;

    /* The jar visits for the flight: one feature instance on two sessions at
     * once corrupts the heap on the way out, so it lives on the async
     * session and is only ever borrowed here -- exclusive by construction,
     * since a Wait freezes the loop every async flight is parked on. */
    if (c && c->jar) {
        soup_session_add_feature(sess, SOUP_SESSION_FEATURE(c->jar));
        jar_borrowed = true;
    }

    /* Over HTTP/2 libsoup sees `canc` only when this stream next has traffic,
     * so the cancel and the guard below end the wait late (or, against a
     * silent server, never).  Not forced away here: an application that needs
     * prompt cancelling asks `Http1` -- docs/agents/network.md. */
    w.msg = msg;
    soup_session_send_async(sess, msg, G_PRIORITY_DEFAULT, canc,
                            on_http_wait_sent, &w);

    http_wait_arm(&w);

    while (!w.done && !w.late)
        g_main_context_iteration(priv, TRUE);

    if (w.late) {
        g_cancellable_cancel(canc);
        while (!w.done)
            g_main_context_iteration(priv, TRUE);
    }

    /*
     * **The body, once the headers are in.** A download's 2xx goes to the file
     * through the chain the callback verbs use, with the guard armed again here
     * and by every block, so a `Timeout` that ends it means that long with
     * nothing. Anything else -- every other answer, and a download's 404 page
     * -- is read into `Body` up to `MaxSize`, refused before a byte when the
     * declared length is past it, with the guard counting the whole flight.
     */
    if (w.in && !w.err) {
        GInputStream *in       = w.in;
        bool          to_file  = save_path &&
                                 SOUP_STATUS_IS_SUCCESSFUL(soup_message_get_status(msg));
        goffset       declared = http_save_total(msg);

        w.in = NULL;
        if (to_file) {
            w.saving = true;
            http_wait_arm(&w);

            HttpSave *save = http_save_new(in, save_path, 0, canc, declared,
                                           on_http_wait_save_tick,
                                           on_http_wait_save_end, &w);

            save->place_ms = HTTP_SAVE_PLACE_WAIT_MS;
            http_save_start(save);
        } else if (max_size > 0 && declared > max_size) {
            g_object_unref(in);
            w.err       = g_error_new_literal(http_too_large_quark(), 0, "too large");
            w.save_done = true;
        } else {
            http_save_start(http_save_new(in, NULL, max_size, canc, declared,
                                          NULL, on_http_wait_body_end, &w));
        }
        while (!w.save_done) {
            if (w.late && !g_cancellable_is_cancelled(canc))
                g_cancellable_cancel(canc);
            g_main_context_iteration(priv, TRUE);
        }
        w.saving = false;
    }
    g_clear_object(&w.in);

    bool late = w.late;

    if (w.guard) {
        g_source_destroy(w.guard);
        g_source_unref(w.guard);
    }
    g_main_context_pop_thread_default(priv);
    g_main_context_unref(priv);
    if (opt_link)
        g_cancellable_disconnect(opt_cancel, opt_link);
    if (hard_link)
        g_cancellable_disconnect(hard, hard_link);
    g_object_unref(canc);
    if (jar_borrowed && c->jar)
        soup_session_remove_feature(sess, SOUP_SESSION_FEATURE(c->jar));
    JS_FreeValue(ctx, progress);

    if (w.err) {
        bool        big  = g_error_matches(w.err, http_too_large_quark(), 0);
        const char *kind = late ? "Timeout" : big ? "TooLarge" :
            (g_error_matches(w.err, G_IO_ERROR, G_IO_ERROR_CANCELLED) ? "Cancelled" :
             w.save_local ? "Error" : http_kind_for(w.err));
        JSValue     ex;

        if (big && !late) {
            char *msgtext = http_too_large_text(who, url, max_size);

            ex = http_throw_text(ctx, msgtext, kind,
                                 (int)soup_message_get_status(msg));
            g_free(msgtext);
        } else if (w.save_local) {
            char *msgtext = http_save_error_text(who, url, save_path,
                                                 bta_gerror_text(w.err));

            ex = http_throw_text(ctx, msgtext, kind, 0);
            g_free(msgtext);
        } else {
            /* A deadline is a cancel underneath, and GLib's sentence for it is
             * "the operation was cancelled": the callback spelling says
             * "timeout", and so does this one. */
            char *msgtext = http_failure_text(who, url,
                                              late ? "timeout" : bta_gerror_text(w.err), msg);

            ex = http_throw_text(ctx, msgtext, kind, (int)soup_message_get_status(msg));
            g_free(msgtext);
        }
        g_clear_error(&w.err);
        if (w.bytes)
            g_bytes_unref(w.bytes);
        g_object_unref(msg);
        http_tls_unref(tls);
        g_free(save_path);
        return ex;
    }

    JSValue res = http_response_object(ctx, msg, w.bytes);

    if (save_path && SOUP_STATUS_IS_SUCCESSFUL(soup_message_get_status(msg)))
        http_record_saved(ctx, res, save_path, w.saved_len);
    if (late)
        JS_SetPropertyStr(ctx, res, "TimedOut", JS_TRUE);
    if (w.bytes)
        g_bytes_unref(w.bytes);
    g_object_unref(msg);
    http_tls_unref(tls);
    g_free(save_path);
    return res;
}

/* Wait argument split: (url, [body], [options]) and no callbacks allowed. */
static JSValue http_wait_call(JSContext *ctx, HttpClientData *c, SoupSession *sess,
                              const char *method, bool takes_body,
                              int argc, JSValueConst *argv, const char *who)
{
    /* `(url, [body], [options], [cancellable])`: borrowed, argv holds it. */
    GCancellable *cancel;

    if (!bta_cancellable_arg(ctx, &argc, argv, 1, who, &cancel))
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "%s(url, [body], [options]): needs a URL", who);
    for (int i = 0; i < argc; i++) {
        if (JS_IsFunction(ctx, argv[i]))
            return JS_ThrowTypeError(ctx,
                "%s takes no callbacks -- Wait answers with a record", who);
    }
    const char *s = JS_ToCString(ctx, argv[0]);

    if (!s)
        return JS_EXCEPTION;
    char *url = g_strdup(s);

    JS_FreeCString(ctx, s);

    JSValueConst body = JS_UNDEFINED;
    JSValueConst opts = JS_UNDEFINED;
    int at = 1;

    if (!takes_body && at < argc && http_is_multipart(argv[at])) {
        g_free(url);
        return JS_ThrowTypeError(ctx, "%s carries no body", who);
    }

    if (takes_body && at < argc && !JS_IsObject(argv[at])) {
        body = argv[at++];
    } else if (takes_body && at < argc && JS_IsObject(argv[at])) {
        /* Object here: body unless it names an opts key -- the same table the
         * async split reads, so the two cannot drift apart again. */
        if (!http_looks_like_opts(ctx, argv[at]))
            body = argv[at++];
    }
    if (at < argc && (JS_IsUndefined(argv[at]) || JS_IsNull(argv[at]))) {
        at++;
    } else if (at < argc) {
        if (!JS_IsObject(argv[at]) || JS_IsArray(argv[at]) || JS_IsFunction(ctx, argv[at])) {
            g_free(url);
            return JS_ThrowTypeError(ctx, "%s: the second argument is the options object", who);
        }
        opts = argv[at++];
    }
    if (at < argc) {
        g_free(url);
        return JS_ThrowTypeError(ctx, "%s: too many arguments", who);
    }

    JSValue r = http_wait(ctx, c, sess, method, url, body, opts, cancel, who);

    g_free(url);
    return r;
}

static JSValue http_client_getwait(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    HttpClientData *c = http_client_or_null(ctx, this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "GetWait: not an Http client");
    return http_wait_call(ctx, c, c->sess_sync, "GET", false, argc, argv, "Http.GetWait");
}

static JSValue http_client_postwait(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    HttpClientData *c = http_client_or_null(ctx, this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "PostWait: not an Http client");
    return http_wait_call(ctx, c, c->sess_sync, "POST", true, argc, argv, "Http.PostWait");
}

static JSValue http_client_verb(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv,
                                const char *method, bool takes_body, const char *who)
{
    HttpClientData *c = http_client_or_null(ctx, this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "%s: not an Http client", method);
    return http_call(ctx, c, c->sess, method, takes_body, false, argc, argv, who);
}

static JSValue http_client_put(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    return http_client_verb(ctx, this_val, argc, argv, "PUT", true, "Http.Put");
}

static JSValue http_client_patch(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    return http_client_verb(ctx, this_val, argc, argv, "PATCH", true, "Http.Patch");
}

static JSValue http_client_delete(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    return http_client_verb(ctx, this_val, argc, argv, "DELETE", false, "Http.Delete");
}

static JSValue http_client_head(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    return http_client_verb(ctx, this_val, argc, argv, "HEAD", false, "Http.Head");
}

static JSValue http_client_verbwait(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv,
                                    const char *method, bool takes_body, const char *who)
{
    HttpClientData *c = http_client_or_null(ctx, this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "%s: not an Http client", method);
    return http_wait_call(ctx, c, c->sess_sync, method, takes_body, argc, argv, who);
}

static JSValue http_client_putwait(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    return http_client_verbwait(ctx, this_val, argc, argv, "PUT", true, "Http.PutWait");
}

static JSValue http_client_patchwait(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv)
{
    return http_client_verbwait(ctx, this_val, argc, argv, "PATCH", true, "Http.PatchWait");
}

static JSValue http_client_deletewait(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv)
{
    return http_client_verbwait(ctx, this_val, argc, argv, "DELETE", false, "Http.DeleteWait");
}

static JSValue http_client_headwait(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    return http_client_verbwait(ctx, this_val, argc, argv, "HEAD", false, "Http.HeadWait");
}

static JSValue http_client_requestwait(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv)
{
    HttpClientData *c = http_client_or_null(ctx, this_val);

    if (!c)
        return JS_ThrowTypeError(ctx, "RequestWait: not an Http client");
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "RequestWait(method, url, [body], [options]): needs a method");
    char *method = http_verb_arg(ctx, argv[0], "Http.RequestWait");

    if (!method)
        return JS_EXCEPTION;
    JSValue r = http_wait_call(ctx, c, c->sess_sync, method, true, argc - 1, argv + 1,
                               "Http.RequestWait");

    g_free(method);
    return r;
}

/* type HttpClient */
static const JSCFunctionListEntry http_client_props[] = {
    /* BaseUrl
     *   what a relative path in a call is relative to, so the program's
     *   requests are one-liners
     */
    JS_CGETSET_DEF("BaseUrl",         http_client_get_baseurl, http_client_set_baseurl),
    /* Headers
     *   sent with every request this client makes — an API key, an `Accept`.
     *   A name or a value a header cannot carry is refused here
     */
    JS_CGETSET_DEF("Headers",         http_client_get_headers, http_client_set_headers),
    /* Timeout
     *   ms before a request is given up on; `0` waits forever for the callback
     *   verbs. The blocking ones use it when it is not zero and otherwise give
     *   up after 30 s — `{ Timeout: 0 }` on the call is the explicit *wait
     *   forever*
     */
    JS_CGETSET_DEF("Timeout",         http_client_get_timeout, http_client_set_timeout),
    /* MaxSize
     *   bytes an answer may hold in memory: **256 MiB when nothing is said**,
     *   `0` (or `Infinity`) for no ceiling, and a request's own `MaxSize`
     *   speaks for that request. A declared length past it is refused before
     *   the body is read, and anything else once it passes it -- counted
     *   decoded, so a small gzip that inflates is held to it too -- with
     *   `Kind: "TooLarge"` and the status the server answered. An answer
     *   written to a file with `SaveTo` is not counted
     */
    JS_CGETSET_DEF("MaxSize",         http_client_get_maxsize, http_client_set_maxsize),
    /* FollowRedirects
     *   follow a `3xx`. Default `true`
     */
    JS_CGETSET_DEF("FollowRedirects", http_client_get_follow,  http_client_set_follow),
    /* Http1
     *   ask for HTTP/1.1 rather than HTTP/2. Default `false`. Over HTTP/2
     *   libsoup notices a cancel only when the server next sends something,
     *   so a `Stop`, a `Timeout` or a `Cancellable` ends a request late; a
     *   program whose requests must stop when told sets this. `{ Http1 }` on
     *   one call does the same for that call. Needs libsoup 3.4; before it a
     *   request asking is refused, naming `SOUP_FORCE_HTTP1`
     */
    JS_CGETSET_DEF("Http1",           http_client_get_http1,   http_client_set_http1),
    /* Language
     *   the `Accept-Language` it asks with
     */
    JS_CGETSET_DEF("Language",        http_client_get_language, http_client_set_language),
    /* Proxy
     *   what to go through: `"default"` (the system's, and the default),
     *   `null` (direct) or an `http(s)://` proxy of your own. The system's
     *   sends the machine's own addresses (`localhost`, `127.0.0.1`, `::1`)
     *   direct everywhere; on Windows it is `HTTP_PROXY`/`HTTPS_PROXY` and
     *   `NO_PROXY` first, then the user's Internet settings -- a fixed proxy
     *   and its exceptions, or automatic detection and a configuration
     *   script, answered by Windows itself
     */
    JS_CGETSET_DEF("Proxy",           http_client_get_proxy, http_client_set_proxy),
    /* Auth
     *   `{ User, Password }`, Basic and preemptive; reads back `null` when
     *   none is set. An explicit `Authorization` header wins over it, and an
     *   explicit `Content-Type` header wins over the one the body's shape
     *   implies
     */
    JS_CGETSET_DEF("Auth",            http_client_get_auth, http_client_set_auth),
    /* Cookies
     *   `false` unless told: `true` keeps a jar of the session's own, so a
     *   login answers the next request. A `Cookie` written in `Headers` is
     *   dropped, as `Authorization` is, by a redirect to another host or port,
     *   and by one from `https` to `http`
     */
    JS_CGETSET_DEF("Cookies",         http_client_get_cookies, http_client_set_cookies),
    /* Tls
     *   `{ Ca, Cert, ClientCert }`, or nothing. `Ca` is a **certificate to
     *   verify the server's against** — the company's own CA on an internal
     *   network, or the server's own file when it is self-signed, which is
     *   exactly the case the system store cannot reach and a per-program file
     *   can. `Cert` is **the server's certificate, pinned**: it must be byte
     *   for byte that one. `ClientCert` is the client's own certificate **and
     *   its private key** in one PEM, presented when the server asks for one
     *   (a file with no key is refused); it does not change what the server is
     *   trusted against. All three files are read where they are assigned, so
     *   a wrong path is a mistake on the next line rather than on the first
     *   internal request. **The system's
     *   store is still trusted**, and a server it already accepts never
     *   reaches the check at all — this is a second opinion, not a replacement
     */
    JS_CGETSET_DEF("Tls",             http_client_get_tls, http_client_set_tls),
    /* UserAgent
     *   sent as-is; `""` sends none — and some servers answer the nameless
     *   with an error
     */
    JS_CGETSET_DEF("UserAgent",       http_client_get_user_agent, http_client_set_user_agent),
    /* Log
     *   `"none"` unless told: `"minimal"`, `"headers"` or `"body"` sends the
     *   traffic through `Logger` at `Debug` — so `Logger.Level = "Debug"`
     *   shows it and a `Handler` takes it; a `Wait`'s never reaches a
     *   `Handler`, since its context is private and its caller is blocked
     */
    JS_CGETSET_DEF("Log",             http_client_get_log, http_client_set_log),
    /* IdleTimeout
     *   ms a pooled connection idles before soup closes it (`0` is soup's own
     *   60 s); soup counts seconds, so anything under one becomes one
     */
    JS_CGETSET_DEF("IdleTimeout",     http_client_get_idle, http_client_set_idle),
    /* MaxConns
     *   how many connections at once, `10` unless told. **Constructor-only**:
     *   soup takes it once, so assigning later throws
     */
    JS_CGETSET_DEF("MaxConns",        http_client_get_maxconns, http_client_set_const),
    /* MaxPerHost
     *   how many of those to one host, `2` unless told. Likewise
     */
    JS_CGETSET_DEF("MaxPerHost",      http_client_get_maxperhost, http_client_set_const),
    /* SocketPath
     *   a Unix socket every connection goes to instead of the URL's host and
     *   port, or `""`: an `Http.Server` with a `SocketPath`, Docker's
     *   `/var/run/docker.sock`. The URL still names the request --
     *   `"http://localhost/info"` -- and its host is sent in `Host:`; no
     *   proxy is asked. **Constructor-only**, as soup takes it; Unix only:
     *   the constructor refuses it on Windows
     */
    JS_CGETSET_DEF("SocketPath",      http_client_get_socketpath, http_client_set_const),
    /* Arities match the shorthands on `Http` for the same verbs: the same
     * call written two ways reports the same `length`. */
    /* Request(method, url, [body], [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   any verb: `GET`, `POST`, `PUT`, `PATCH`, `DELETE`, `HEAD`; anything
     *   else is refused, in the blocking spelling too
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("Request",     5, http_client_request),
    /* Get(url, [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   the ordinary read. **`{ SaveTo: path }` writes the answer to that file as it
     *   arrives**, one block in memory whatever its size: the record then has
     *   `Saved` (the path) and `Length` (the bytes written) and an empty
     *   `Body`, and nothing is left under any name if it does not finish. A
     *   2xx goes to the file; anything else is answered into `Body` with no
     *   file made. `Progress(received, total, handle)` beside it is told how
     *   far it got, at most ten times a second and once at the end (`total`
     *   `-1` with no declared length), and **`Timeout` is then the silence
     *   allowed, not the length** -- a download that keeps arriving is never
     *   cut. `Request` takes the same, with any verb but `HEAD`.
     *   **`MaxSize`** (256 MiB unless asked, `0` no ceiling) is what `Body`
     *   may hold: past it the answer is `Kind: "TooLarge"`
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("Get",         4, http_client_get),
    /* Post(url, body, [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   `body` is text, [`Bytes`](docs/reference/globals/Bytes.md), an object
     *   (canonical JSON, `application/json`) or a
     *   [`Multipart`](docs/reference/globals/Http.md#uploads)
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("Post",        5, http_client_post),
    /* Put(url, body, [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   the same, for a replacement
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("Put",         5, http_client_put),
    /* Patch(url, body, [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   the same, for part of one
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("Patch",       5, http_client_patch),
    /* Delete(url, [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   no body, like `Get`
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("Delete",      4, http_client_delete),
    /* Head(url, [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   the headers and no body, for *is it there* and *has it changed*
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, MaxSize
     */
    JS_CFUNC_DEF("Head",        4, http_client_head),
    /* Stream(method, url, [body], [options], onLine, [onDone], [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   the answer **as it arrives**: `onLine(line, handle)` once per text
     *   line, the newline stripped, blank lines included. Method-first like
     *   `Request`, so a `POST` whose answer comes in pieces needs no second
     *   name. **A line may be 1 MiB**: one that grows past it with no end
     *   ends the stream with `Kind: "TooLarge"`, and an answer that is not a
     *   2xx is read into `Body` up to `MaxSize`
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, MaxSize
     */
    JS_CFUNC_DEF("Stream",      6, http_client_stream),
    /* RequestWait(method, url, [body], [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking spelling: answers with the record, **throws** on
     *   transport failure — and what it throws carries the same `Kind` and
     *   `Status` the callback would have been handed. **With no `Timeout` it
     *   gives up after 30 s**, and `{ Timeout: 0 }` waits forever. A
     *   `Cancellable` last ends the flight when raised -- in a task,
     *   `this.Cancellable` is how `Stop` reaches it
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("RequestWait", 5, http_client_requestwait),
    /* GetWait(url, [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking `Get`. **With no `Timeout` it gives up after 30 s**, and
     *   `{ Timeout: 0 }` waits forever. `SaveTo` and `Progress` as on `Get`: the
     *   download goes to the file, `Progress` is called on this thread --
     *   in a task, `this.Report` hands it to the window -- and the 30 s are
     *   then 30 s with nothing arriving
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("GetWait",     3, http_client_getwait),
    /* PostWait(url, body, [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking `Post`. **With no `Timeout` it gives up after 30 s**, and
     *   `{ Timeout: 0 }` waits forever
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("PostWait",    4, http_client_postwait),
    /* PutWait(url, body, [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking `Put`. **With no `Timeout` it gives up after 30 s**, and
     *   `{ Timeout: 0 }` waits forever
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("PutWait",     4, http_client_putwait),
    /* PatchWait(url, body, [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking `Patch`. **With no `Timeout` it gives up after 30 s**, and
     *   `{ Timeout: 0 }` waits forever
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("PatchWait",   4, http_client_patchwait),
    /* DeleteWait(url, [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking `Delete`. **With no `Timeout` it gives up after 30 s**,
     *   and `{ Timeout: 0 }` waits forever
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("DeleteWait",  3, http_client_deletewait),
    /* HeadWait(url, [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking `Head`. **With no `Timeout` it gives up after 30 s**, and
     *   `{ Timeout: 0 }` waits forever
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, MaxSize
     */
    JS_CFUNC_DEF("HeadWait",    3, http_client_headwait),
};

/* ------------------------------------------------------- Http global */

static JSValue http_client_new(JSContext *ctx, int max_conns, int max_per_host,
                               char *socket_path)
{
    JSValue proto = JS_GetClassProto(ctx, http_client_class_id);
    JSValue obj = JS_NewObjectProtoClass(ctx, proto, http_client_class_id);

    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj)) {
        g_free(socket_path);
        return obj;
    }
    HttpClientData *c = g_new0(HttpClientData, 1);

    c->sess = http_session_new(max_conns, max_per_host, socket_path);
    /* The blocking twin: same settings, separate pool (see the struct). */
    c->sess_sync = http_session_new(max_conns, max_per_host, socket_path);
    c->socket_path = socket_path;   /* the reference moves */
    c->headers = JS_UNDEFINED;
    c->timeout_ms = 0;
    c->follow = true;
    c->max_size = HTTP_MAX_SIZE_DEFAULT;
    c->max_conns = max_conns;
    c->max_per_host = max_per_host;
    JS_SetOpaque(obj, c);
    return obj;
}

/* A text option out of the constructor's object: NULL and nothing set when
 * absent, NULL with an exception pending when it cannot be read. Reading it
 * inline and carrying on with `if (s)` left the exception pending and the
 * option unset, where the matching setters refuse -- one object, two answers
 * for the same bad value. Empty text means "send none", which is what the
 * setters mean by it too. */
/* `header` names the class when the option goes out as a header, and is NULL
 * when it does not. */
static bool http_text_opt(JSContext *ctx, JSValueConst opts, const char *key,
                          const char *header, char **out)
{
    JSValue v;
    const char *cs;

    if (!JS_IsObject(opts))
        return true;
    v = JS_GetPropertyStr(ctx, opts, key);
    if (JS_IsUndefined(v) || JS_IsNull(v)) {
        JS_FreeValue(ctx, v);
        return true;
    }
    cs = header ? http_header_cstring(ctx, v, header, key) : JS_ToCString(ctx, v);
    JS_FreeValue(ctx, v);
    if (!cs)
        return false;
    g_free(*out);
    *out = cs[0] ? g_strdup(cs) : NULL;
    JS_FreeCString(ctx, cs);
    return true;
}

static JSValue js_http_client(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    JSValueConst opts = JS_UNDEFINED;
    int max_conns = 10;
    int max_per_host = 2;

    /* A URL where the options go is what somebody coming from `fetch` writes,
     * and reading it as "no options given" configures nothing while looking
     * like it worked. */
    if (argc > 0 && !JS_IsUndefined(argv[0]) && !JS_IsNull(argv[0])) {
        if (!JS_IsObject(argv[0]) || JS_IsArray(argv[0]) || JS_IsFunction(ctx, argv[0]))
            return JS_ThrowTypeError(ctx,
                "Http.Client([options]): the options are an object -- "
                "a BaseUrl goes in one, as { BaseUrl: \"...\" }");
        opts = argv[0];
    }
    if (!bta_options_refuse_who(ctx, opts, "Http.Client"))
        return JS_EXCEPTION;

    if (JS_IsObject(opts)) {
        /* Constructor-only, like soup's own: read before either session
         * exists, since afterwards there is nothing to set them on. */
        if (!http_int_opt(ctx, opts, "MaxConns", 10, &max_conns) ||
            !http_int_opt(ctx, opts, "MaxPerHost", 2, &max_per_host)) {
            return JS_EXCEPTION;
        }
        if (max_conns < 1 || max_per_host < 1) {
            return JS_ThrowRangeError(ctx,
                "Http.Client: MaxConns and MaxPerHost count connections, so 1 at least");
        }
    }
    /* `SocketPath` is soup's construct-only `remote-connectable`: read here,
     * before either session exists. */
    char *socket_path = NULL;

    if (JS_IsObject(opts) && !http_text_opt(ctx, opts, "SocketPath", NULL, &socket_path))
        return JS_EXCEPTION;
    if (socket_path && !socket_path[0])
        g_clear_pointer(&socket_path, g_free);
#ifdef G_OS_WIN32
    if (socket_path) {
        g_free(socket_path);
        return JS_ThrowPlainError(ctx, "Http.Client: a Unix socket is not available "
                                       "on Windows");
    }
#else
    if (socket_path && strlen(socket_path) > bta_unix_path_max()) {
        JSValue e = bta_throw_text(ctx, "Http.Client: '%s' is longer than the %u "
                                        "bytes a Unix socket can name",
                                   socket_path, (unsigned)bta_unix_path_max());

        g_free(socket_path);
        return e;
    }
#endif
    JSValue obj = http_client_new(ctx, max_conns, max_per_host, socket_path);

    if (JS_IsException(obj))
        return obj;
    HttpClientData *c = http_client_data(obj);

    if (JS_IsObject(opts)) {
        if (!http_text_opt(ctx, opts, "BaseUrl", NULL, &c->base_url)) {
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }

        JSValue h = JS_GetPropertyStr(ctx, opts, "Headers");

        if (!JS_IsUndefined(h) && !JS_IsNull(h)) {
            if (!JS_IsObject(h) || JS_IsArray(h) || JS_IsFunction(ctx, h)) {
                JS_FreeValue(ctx, h);
                JS_FreeValue(ctx, obj);
                return JS_ThrowTypeError(ctx, "Http.Client: Headers must be an object");
            }
            if (!http_headers_put(ctx, h, NULL, "Http.Client")) {
                JS_FreeValue(ctx, h);
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
            c->headers = JS_DupValue(ctx, h);
        }
        JS_FreeValue(ctx, h);

        if (!http_max_opt(ctx, opts, HTTP_MAX_SIZE_DEFAULT, "Http.Client",
                          &c->max_size)) {
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }
        if (!http_int_opt(ctx, opts, "Timeout", 0, &c->timeout_ms)) {
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }
        if (c->timeout_ms < 0) {
            JS_FreeValue(ctx, obj);
            return JS_ThrowRangeError(ctx, "Http.Client: Timeout is negative");
        }
        bool present = false;

        c->follow = http_bool_opt(ctx, opts, "FollowRedirects", true, &present);
        c->http1  = http_bool_opt(ctx, opts, "Http1", false, &present);

        if (!http_text_opt(ctx, opts, "Language", "Http.Client", &c->language)) {
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }

        JSValue px = JS_GetPropertyStr(ctx, opts, "Proxy");

        if (!JS_IsUndefined(px)) {
            bool off = false;
            char *url = NULL;

            if (!http_proxy_value(ctx, px, "Http.Client", &off, &url)) {
                JS_FreeValue(ctx, px);
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
            c->proxy_off = off;
            g_free(c->proxy_url);
            c->proxy_url = url;
        }
        JS_FreeValue(ctx, px);

        JSValue au = JS_GetPropertyStr(ctx, opts, "Auth");

        if (!JS_IsUndefined(au) && !JS_IsNull(au)) {
            if (!http_parse_auth(ctx, au, "Http.Client", &c->auth_user, &c->auth_pass)) {
                JS_FreeValue(ctx, au);
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
        }
        JS_FreeValue(ctx, au);

        JSValue ck = JS_GetPropertyStr(ctx, opts, "Cookies");

        if (!JS_IsUndefined(ck) && !JS_IsNull(ck))
            c->cookies = JS_ToBool(ctx, ck) > 0;
        JS_FreeValue(ctx, ck);

        JSValue tv = JS_GetPropertyStr(ctx, opts, "Tls");

        if (!http_tls_parse(ctx, tv, "Http.Client", &c->tls)) {
            JS_FreeValue(ctx, tv);
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }
        JS_FreeValue(ctx, tv);

        JSValue lv = JS_GetPropertyStr(ctx, opts, "Log");

        if (!JS_IsUndefined(lv) && !JS_IsNull(lv)) {
            int level = SOUP_LOGGER_LOG_NONE;

            if (!http_log_value(ctx, lv, "Http.Client", &level)) {
                JS_FreeValue(ctx, lv);
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
            c->log_level = level;
        }
        JS_FreeValue(ctx, lv);

        if (!http_text_opt(ctx, opts, "UserAgent", "Http.Client", &c->user_agent)) {
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }

        if (!http_int_opt(ctx, opts, "IdleTimeout", 0, &c->idle_ms)) {
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }
        if (c->idle_ms < 0) {
            JS_FreeValue(ctx, obj);
            return JS_ThrowRangeError(ctx, "Http.Client: IdleTimeout is negative");
        }

        http_client_apply_session(c);
    }
    return obj;
}

static JSValue js_http_request(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx,
            "Http.Request(method, url, [body], [options], onDone, [onError]): needs a method");
    char *method = http_verb_arg(ctx, argv[0], "Http.Request");

    if (!method)
        return JS_EXCEPTION;
    JSValue r = http_call(ctx, NULL, http_default_session, method, true, false,
                          argc - 1, argv + 1, "Http.Request");

    g_free(method);
    return r;
}

static JSValue js_http_stream(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx,
            "Http.Stream(method, url, [body], [options], onLine, [onDone], [onError]): "
            "needs a method");
    char *method = http_verb_arg(ctx, argv[0], "Http.Stream");

    if (!method)
        return JS_EXCEPTION;
    JSValue r = http_call(ctx, NULL, http_default_session, method, true, true,
                          argc - 1, argv + 1, "Http.Stream");

    g_free(method);
    return r;
}

static JSValue js_http_get(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    return http_call(ctx, NULL, http_default_session, "GET", false, false, argc, argv, "Http.Get");
}

static JSValue js_http_post(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    return http_call(ctx, NULL, http_default_session, "POST", true, false, argc, argv, "Http.Post");
}

static JSValue js_http_requestwait(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Http.RequestWait(method, url, [body], [options]): needs a method");
    char *method = http_verb_arg(ctx, argv[0], "Http.RequestWait");

    if (!method)
        return JS_EXCEPTION;
    JSValue r = http_wait_call(ctx, NULL, http_sync_session(ctx), method, true,
                               argc - 1, argv + 1, "Http.RequestWait");

    g_free(method);
    return r;
}

static JSValue js_http_getwait(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    return http_wait_call(ctx, NULL, http_sync_session(ctx), "GET", false,
                          argc, argv, "Http.GetWait");
}

static JSValue js_http_postwait(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    return http_wait_call(ctx, NULL, http_sync_session(ctx), "POST", true,
                          argc, argv, "Http.PostWait");
}

static JSValue js_http_verb(JSContext *ctx, int argc, JSValueConst *argv,
                            const char *method, bool takes_body, const char *who)
{
    return http_call(ctx, NULL, http_default_session, method, takes_body, false,
                     argc, argv, who);
}

static JSValue js_http_put(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    return js_http_verb(ctx, argc, argv, "PUT", true, "Http.Put");
}

static JSValue js_http_patch(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    return js_http_verb(ctx, argc, argv, "PATCH", true, "Http.Patch");
}

static JSValue js_http_delete(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    return js_http_verb(ctx, argc, argv, "DELETE", false, "Http.Delete");
}

static JSValue js_http_head(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    return js_http_verb(ctx, argc, argv, "HEAD", false, "Http.Head");
}

static JSValue js_http_verbwait(JSContext *ctx, int argc, JSValueConst *argv,
                                const char *method, bool takes_body, const char *who)
{
    return http_wait_call(ctx, NULL, http_sync_session(ctx), method, takes_body,
                          argc, argv, who);
}

static JSValue js_http_putwait(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    return js_http_verbwait(ctx, argc, argv, "PUT", true, "Http.PutWait");
}

static JSValue js_http_patchwait(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    return js_http_verbwait(ctx, argc, argv, "PATCH", true, "Http.PatchWait");
}

static JSValue js_http_deletewait(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    return js_http_verbwait(ctx, argc, argv, "DELETE", false, "Http.DeleteWait");
}

static JSValue js_http_headwait(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    return js_http_verbwait(ctx, argc, argv, "HEAD", false, "Http.HeadWait");
}

/*
 * What a worker gets: the blocking spelling, and only it.  Each call runs on
 * the thread's own `SoupSession` (`http_sync_session`), because the global one
 * belongs to the main thread.  The callback verbs attach sources to the loop,
 * which is the rule a worker cannot break; `Http.Client` would hand out that
 * same unsafe surface, so it is not here either.
 */
static const JSCFunctionListEntry http_worker_props[] = {
    JS_CFUNC_DEF("RequestWait", 5, js_http_requestwait),
    JS_CFUNC_DEF("GetWait",     3, js_http_getwait),
    JS_CFUNC_DEF("PostWait",    4, js_http_postwait),
    JS_CFUNC_DEF("PutWait",     4, js_http_putwait),
    JS_CFUNC_DEF("PatchWait",   4, js_http_patchwait),
    JS_CFUNC_DEF("DeleteWait",  3, js_http_deletewait),
    JS_CFUNC_DEF("HeadWait",    3, js_http_headwait),
};

static JSValue websocket_worker_construct(JSContext *ctx, JSValueConst new_target,
                                          int argc, JSValueConst *argv);

void bta_http_init_worker(JSContext *ctx, JSValue global)
{
    http_multipart_init(ctx, global);

    JSValue http = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, http, http_worker_props,
                               G_N_ELEMENTS(http_worker_props));
    JS_SetPropertyStr(ctx, global, "Http", http);
    JS_SetPropertyStr(ctx, global, "WebSocket",
                      JS_NewCFunction2(ctx, websocket_worker_construct, "WebSocket", 0,
                                       JS_CFUNC_constructor, 0));
}

static JSValue js_http_server(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv);

static const JSCFunctionListEntry http_props[] = {
    /* Client([options]) -> HttpClient
     *   a client with its own session: `BaseUrl`, `Headers`, `Timeout` (ms,
     *   `0` waits forever for the callback verbs), `FollowRedirects` (default
     *   `true`), `Http1` (default `false`), `Language`,
     *   `UserAgent`, `Proxy`, `Auth`, `Cookies`, `IdleTimeout`, `MaxConns`,
     *   `MaxPerHost`, `MaxSize` (bytes an answer may hold in memory, 256 MiB
     *   unless asked). The options are an object — a bare URL is refused
     *   @options BaseUrl, Headers, Timeout, FollowRedirects, Http1, Language, UserAgent, Proxy, Auth, Cookies, IdleTimeout, MaxConns, MaxPerHost, MaxSize, SocketPath, Tls, Log
     */
    JS_CFUNC_DEF("Client",      1, js_http_client),
    /* Server([options]) -> HttpServer
     *   a listener of its own, for a static file server, a local API, a
     *   callback endpoint. Everything about it is on
     *   [`HttpServer`](docs/reference/globals/HttpServer.md)
     *   @options Port, Host, ServerName, SocketPath, Tls, Allow, Auth
     */
    JS_CFUNC_DEF("Server",      1, js_http_server),
    /* Request(method, url, [body], [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   any verb: `GET`, `POST`, `PUT`, `PATCH`, `DELETE`, `HEAD`; anything
     *   else is refused, in the blocking spelling too
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("Request",     5, js_http_request),
    /* Get(url, [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   the ordinary read. **`{ SaveTo: path }` writes the answer to that file as it
     *   arrives**, one block in memory whatever its size: the record then has
     *   `Saved` (the path) and `Length` (the bytes written) and an empty
     *   `Body`, and nothing is left under any name if it does not finish. A
     *   2xx goes to the file; anything else is answered into `Body` with no
     *   file made. `Progress(received, total, handle)` beside it is told how
     *   far it got, at most ten times a second and once at the end (`total`
     *   `-1` with no declared length), and **`Timeout` is then the silence
     *   allowed, not the length** -- a download that keeps arriving is never
     *   cut. `Request` takes the same, with any verb but `HEAD`.
     *   **`MaxSize`** (256 MiB unless asked, `0` no ceiling) is what `Body`
     *   may hold: past it the answer is `Kind: "TooLarge"`
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("Get",         4, js_http_get),
    /* Post(url, body, [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   `body` is text, [`Bytes`](docs/reference/globals/Bytes.md), an object
     *   (canonical JSON, `application/json`) or a
     *   [`Multipart`](docs/reference/globals/Http.md#uploads)
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("Post",        5, js_http_post),
    /* Put(url, body, [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   the same, for a replacement
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("Put",         5, js_http_put),
    /* Patch(url, body, [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   the same, for part of one
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("Patch",       5, js_http_patch),
    /* Delete(url, [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   no body, like `Get`
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("Delete",      4, js_http_delete),
    /* Head(url, [options], onDone, [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   the headers and no body, for *is it there* and *has it changed*
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, MaxSize
     */
    JS_CFUNC_DEF("Head",        4, js_http_head),
    /* Stream(method, url, [body], [options], onLine, [onDone], [onError]) -> { Running, TimedOut, Url, Method, Stop }
     *   the answer **as it arrives**: `onLine(line, handle)` once per text
     *   line, the newline stripped, blank lines included. Method-first like
     *   `Request`, so a `POST` whose answer comes in pieces needs no second
     *   name. **A line may be 1 MiB**: one that grows past it with no end
     *   ends the stream with `Kind: "TooLarge"`, and an answer that is not a
     *   2xx is read into `Body` up to `MaxSize`
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, MaxSize
     */
    JS_CFUNC_DEF("Stream",      6, js_http_stream),
    /* RequestWait(method, url, [body], [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking spelling: answers with the record, **throws** on
     *   transport failure — and what it throws carries the same `Kind` and
     *   `Status` the callback would have been handed. A `Cancellable` last
     *   ends the flight when raised -- in a task, `this.Cancellable` is how
     *   `Stop` reaches it
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("RequestWait", 5, js_http_requestwait),
    /* GetWait(url, [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking `Get`. `SaveTo` and `Progress` as on `Get`; in a task,
     *   `Progress` runs on the worker and `this.Report` hands it on
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("GetWait",     3, js_http_getwait),
    /* PostWait(url, body, [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking `Post`
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("PostWait",    4, js_http_postwait),
    /* PutWait(url, body, [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking `Put`
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("PutWait",     4, js_http_putwait),
    /* PatchWait(url, body, [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking `Patch`
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("PatchWait",   4, js_http_patchwait),
    /* DeleteWait(url, [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking `Delete`
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, SaveTo, Progress, MaxSize
     */
    JS_CFUNC_DEF("DeleteWait",  3, js_http_deletewait),
    /* HeadWait(url, [options], [cancellable]) -> { Status, Reason, Headers, Body, Url }
     *   the blocking `Head`
     *   @options Query, Headers, Timeout, FollowRedirects, ContentType, Body, Auth, Http1, MaxSize
     */
    JS_CFUNC_DEF("HeadWait",    3, js_http_headwait),
};

/* ------------------------------------------------------- Server */

/* What a request body may weigh when the program says nothing: a webhook's
 * JSON, a form, an upload for `Multipart` -- and not a hole where a body grows
 * until the process dies.  `MaxBody: 0` is the explicit *no limit*. */
#define HTTP_SERVER_MAX_BODY (1024 * 1024)

/* One listening socket set, answered on the loop that runs the application:
 * a server belongs to the loop the way a watch does, so creation and
 * dispatch share the default context by construction -- the affinity question
 * that made Wait need two sessions never arises here. Running servers are
 * counted in pending (a console server that returned from main with nothing
 * owed would exit before its first request) and disconnected on the way out,
 * or the port stays held past the program. */
typedef struct HttpServerData HttpServerData;

struct HttpServerData {
    JSContext   *ctx;       /* the loop's, for building a request object */
    SoupServer  *server;    /* NULL until Start, and after Stop */
    JSValue      handler;   /* Request fn, duplicated -- reported via gc_mark */
    JSValue      ws_handler;/* WebSocket fn, duplicated -- reported via gc_mark */
    GPtrArray   *ws_clients;/* JSValue *: the live server-side WebSockets */
    char       **ws_protocols; /* subprotocols offered, read at Start */
    char        *ws_origin;    /* the only Origin allowed, read at Start */
    guint        ws_keepalive; /* seconds between pings; 0 is off */
    bool         running;
    int          in_handler; /* on_server_request calls inside Request now */
    JSValue      keep;       /* listening: a reference to self, till Stop */
    int          port;       /* declared until Start, actual after */
    char        *url;        /* actual base URL after Start */
    char        *unix_path;  /* SocketPath; NULL for TCP */
    bool         unix_bound; /* the socket file is ours to unlink */
    bool         local;      /* loopback only (default) vs all interfaces */
    char        *server_name;
    char        *tls_cert;   /* files; NULL is plain HTTP */
    char        *tls_key;
    char        *tls_client_ca; /* client certificate CA; NULL none */
    bool         tls_require_client;
    GTlsDatabase *tls_db;       /* the client CA database; kept for the server */
    char       **allow;      /* NULL is open; else exact IPs, NULL-terminated */
    GPtrArray   *allow_masks;/* the CIDR entries of Allow, GInetAddressMask* */
    char        *auth_realm;
    GHashTable  *auth_users; /* user -> pass; NULL is open */
    SoupAuthDomain *auth_domain; /* live while running with Auth (server-owned) */
    int          max_body;   /* bytes accepted; 0 is no limit */
    /*
     * Stop() asked from inside a handler, and the idle that finishes it.
     * `soup_server_disconnect` during dispatch drops the connection with the
     * response already written but not yet sent, so a `/shutdown` endpoint --
     * `req.Answer(200, "bye"); srv.Stop();` -- answered the client with a
     * closed connection instead of the "bye". The disconnect waits for the
     * handler to return and soup to send.
     */
    bool         stopping;
    guint        stop_idle;
} ;

/* ------------------------------------------------------------ WebSocket */

/* One connection, client or server side.  The client owns its `SoupSession`
 * until the handshake finishes and a self-reference (`keep`) while it is
 * connecting or open; a server-side wrapper is held by its server's
 * `ws_clients` array, because the callback that hands it to JavaScript drops
 * the local reference when it returns. */
typedef struct {
    JSContext   *ctx;
    JSValue      self;          /* BORROWED */
    JSValue      keep;          /* client, connecting/open: a reference to self */
    JSValue      on_open;
    JSValue      on_message;
    JSValue      on_closed;
    JSValue      on_error;
    JSValue      headers;       /* constructor Headers, duplicated; server: the handshake's */
    JSValue      query;         /* server: the upgrade's query, duplicated */
    char       **protocols;     /* constructor Protocols, NULL-terminated */
    char        *url;
    char        *origin;

    SoupWebsocketConnection *conn;  /* owned once the handshake answers */
    SoupSession *session;           /* client, until the handshake answers */
    SoupMessage *msg;               /* client, until the handshake answers */
    GCancellable *cancel;
    HttpServerData *server;         /* server side: whose array holds us */

    bool client;
    bool connecting;
    bool open;
    bool closing;
    bool closed;
    bool in_pending;    /* client: the console loop waits for us */

    /* `MaxSize`: the longest message taken, 0 for no ceiling.  soup's own is
     * 128 KiB, on both sides, and a byte more ended the connection. */
    goffset max_size;

    gulong sig_message;
    gulong sig_error;
    gulong sig_closed;
} WebSocketData;

static JSClassID websocket_class_id;
static GList *websocket_live;   /* client wrappers connecting or open */
static GList *websocket_jobs;   /* client handshakes in flight */

typedef struct {
    WebSocketData *w;
    JSValue        ref;
} WebSocketJob;

static void websocket_job_free(WebSocketJob *j)
{
    websocket_jobs = g_list_remove(websocket_jobs, j);
    JS_FreeValue(j->w->ctx, j->ref);
    g_free(j);
}

static WebSocketData *websocket_data(JSValueConst v)
{
    return JS_GetOpaque(v, websocket_class_id);
}

/* A frame past the limit: soup says so with the close code it answers with. */
static bool websocket_too_big(const GError *err)
{
    return err && err->domain == SOUP_WEBSOCKET_ERROR &&
           err->code == SOUP_WEBSOCKET_CLOSE_TOO_BIG;
}

#define WS_TOTAL_LIMIT "max-total-message-size"
#define WS_FIXED_TOTAL ((goffset)128 * 1024)

/*
 * Whether this libsoup takes 128 KiB from a client and not a byte more.
 *
 * A message in many frames had no ceiling (CVE-2025-32049).  3.8 has it as a
 * property; distributions carry the fix on 3.6 (Fedora's 3.6.6-11, measured)
 * with the number written in the server's half and nothing to raise it by.
 * That build is told by the function the fix brought, without the property.
 */
static bool websocket_total_is_fixed(SoupWebsocketConnection *conn)
{
    static int fixed = -1;

    if (fixed < 0) {
        GModule *self  = g_module_open(NULL, 0);
        gpointer found = NULL;

        fixed = !g_object_class_find_property(G_OBJECT_GET_CLASS(conn), WS_TOTAL_LIMIT) &&
                self && g_module_symbol(self,
                    "soup_websocket_extension_process_incoming_message_with_limit", &found);
        if (self)
            g_module_close(self);
    }
    return fixed;
}

/* The ceiling, on a connection: a frame's and a whole message's.  Where it
 * cannot be raised, `max_size` is what there is, so `MaxSize` says it. */
static void websocket_apply_max(WebSocketData *w)
{
    if (!w->conn)
        return;
    if (!w->client && (!w->max_size || w->max_size > WS_FIXED_TOTAL) &&
        websocket_total_is_fixed(w->conn))
        w->max_size = WS_FIXED_TOTAL;

    soup_websocket_connection_set_max_incoming_payload_size(w->conn,
                                                            (guint64)w->max_size);
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(w->conn), WS_TOTAL_LIMIT))
        g_object_set(w->conn, WS_TOTAL_LIMIT, (guint64)w->max_size, NULL);
}

static const char *websocket_kind_for(const GError *err)
{
    if (!err)
        return "Error";
    if (websocket_too_big(err))
        return "TooLarge";
    if (err->domain == G_TLS_ERROR)
        return "Tls";
    if (err->domain == G_RESOLVER_ERROR)
        return "Dns";
    /* soup's own: the upgrade refused or malformed while connecting, a frame
     * that broke the protocol once open. */
    if (err->domain == SOUP_WEBSOCKET_ERROR)
        return err->code == SOUP_WEBSOCKET_ERROR_NOT_WEBSOCKET ||
               err->code == SOUP_WEBSOCKET_ERROR_BAD_HANDSHAKE ||
               err->code == SOUP_WEBSOCKET_ERROR_BAD_ORIGIN ? "Handshake" : "Protocol";
    if (err->domain == G_IO_ERROR) {
        switch (err->code) {
        case G_IO_ERROR_HOST_NOT_FOUND:      return "Dns";
        case G_IO_ERROR_CONNECTION_REFUSED:  return "Refused";
        case G_IO_ERROR_TIMED_OUT:           return "Timeout";
        case G_IO_ERROR_PERMISSION_DENIED:   return "NotAllowed";
        default: break;
        }
    }
    return "Error";
}

/*
 * **What a refused upgrade says.** soup's WebSocket errors are not in
 * `bta_gerror_text`'s table (it is linked where soup is not), so a `401` from
 * the server's gate reached `OnError` as "soup-websocket-error-quark 1": the
 * domain and the code, true and useless. The sentence names the answer when
 * there was one -- `Status` carries it as a number too -- and falls back to
 * the shared table for everything that is not soup's.
 */
static char *websocket_error_text(const GError *err, const char *url, guint status,
                                  goffset max)
{
    if (websocket_too_big(err))
        return g_strdup_printf("a message arrived that is larger than MaxSize (%"
                               G_GINT64_FORMAT " bytes)", (gint64)max);
    if (err && err->domain == SOUP_WEBSOCKET_ERROR) {
        switch (err->code) {
        case SOUP_WEBSOCKET_ERROR_NOT_WEBSOCKET:
            if (status > 0)
                return g_strdup_printf("'%s' answered %u instead of switching to "
                                       "WebSocket", url ? url : "", status);
            return g_strdup_printf("'%s' did not switch to WebSocket", url ? url : "");
        case SOUP_WEBSOCKET_ERROR_BAD_HANDSHAKE:
            return g_strdup_printf("'%s' answered the WebSocket handshake wrongly",
                                   url ? url : "");
        case SOUP_WEBSOCKET_ERROR_BAD_ORIGIN:
            return g_strdup_printf("'%s' refused the Origin", url ? url : "");
        default:
            return g_strdup("the WebSocket broke the protocol");
        }
    }
    return g_strdup(err ? bta_gerror_text(err) : "the WebSocket failed");
}

static JSValue websocket_error_object(JSContext *ctx, const char *kind,
                                      const char *detail, guint status)
{
    JSValue e = JS_NewObject(ctx);

    JS_SetPropertyStr(ctx, e, "Message", JS_NewString(ctx, detail ? detail : ""));
    JS_SetPropertyStr(ctx, e, "Kind", JS_NewString(ctx, kind));
    JS_SetPropertyStr(ctx, e, "Status", JS_NewInt32(ctx, (int32_t)status));
    return e;
}

static void websocket_emit(WebSocketData *w, JSValueConst fn, int argc,
                           JSValueConst *argv)
{
    /* Taken first: a handler that stops its server drops the array's reference,
     * and then `self` is the last one -- `w` is gone once it is let go. */
    JSContext *ctx = w->ctx;

    if (!JS_IsFunction(ctx, fn))
        return;

    JSValue self = JS_DupValue(ctx, w->self);
    JSValue call = JS_DupValue(ctx, fn);
    JSValue r    = JS_Call(ctx, call, self, argc, argv);

    if (JS_IsException(r))
        bta_dump_error(ctx);
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, call);
    JS_FreeValue(ctx, self);
    bta_drain_jobs(JS_GetRuntime(ctx));
}

static void websocket_server_remove(WebSocketData *w)
{
    HttpServerData *s = w->server;

    if (!s || !s->ws_clients) {
        w->server = NULL;
        return;
    }
    for (guint i = 0; i < s->ws_clients->len; i++) {
        JSValue *slot = g_ptr_array_index(s->ws_clients, i);

        if (JS_GetOpaque(*slot, websocket_class_id) == w) {
            w->server = NULL;
            g_ptr_array_remove_index(s->ws_clients, i);
            JS_FreeValue(w->ctx, *slot);
            g_free(slot);
            return;
        }
    }
    w->server = NULL;
}

/* The C half: no JavaScript, safe from a finalizer and from Stop. */
static void websocket_close_conn(WebSocketData *w)
{
    if (w->conn) {
        if (w->sig_message)
            g_signal_handler_disconnect(w->conn, w->sig_message);
        if (w->sig_error)
            g_signal_handler_disconnect(w->conn, w->sig_error);
        if (w->sig_closed)
            g_signal_handler_disconnect(w->conn, w->sig_closed);
        w->sig_message = w->sig_error = w->sig_closed = 0;
        if (soup_websocket_connection_get_state(w->conn) == SOUP_WEBSOCKET_STATE_OPEN)
            soup_websocket_connection_close(w->conn, 1000, "");
        g_clear_object(&w->conn);
    }
    g_clear_object(&w->session);
    g_clear_object(&w->msg);
    g_clear_object(&w->cancel);
    w->connecting = false;
    w->open       = false;
    w->closing    = true;
}

static void websocket_close_full(WebSocketData *w, bool finalizing)
{
    if (w->connecting) {
        /* The handshake owns the session and this wrapper until it answers;
         * cancel it and let `on_ws_connect` do the cleanup. */
        if (w->cancel)
            g_cancellable_cancel(w->cancel);
        w->closing = true;
        w->closed  = true;
        return;
    }

    websocket_close_conn(w);
    websocket_server_remove(w);
    if (w->in_pending) {
        w->in_pending = false;
        websocket_live = g_list_remove(websocket_live, w);
    }
    w->closed = true;

    if (!finalizing && !JS_IsUndefined(w->keep)) {
        JSValue keep = w->keep;

        w->keep = JS_UNDEFINED;
        /* Last: this may be the reference that finalizes the wrapper. */
        JS_FreeValue(w->ctx, keep);
    }
}

static void websocket_force_close(WebSocketData *w)
{
    if (w->cancel)
        g_cancellable_cancel(w->cancel);
    w->connecting = false;
    websocket_close_full(w, false);
}

static void websocket_emit_error(WebSocketData *w, const GError *err, guint status)
{
    JSContext *ctx  = w->ctx;          /* `w` may not survive the handler */
    char      *text = websocket_error_text(err, w->url, status, w->max_size);
    JSValue    e    = websocket_error_object(ctx, websocket_kind_for(err), text, status);

    g_free(text);
    websocket_emit(w, w->on_error, 1, &e);
    JS_FreeValue(ctx, e);
}

/* `OnClosed`, and the reason with it: 0 when no close frame said a code. */
static void websocket_emit_closed(WebSocketData *w, int code, const char *reason)
{
    JSContext *ctx     = w->ctx;
    JSValue    argv[2] = { JS_NewInt32(ctx, code), JS_NewString(ctx, reason ? reason : "") };

    websocket_emit(w, w->on_closed, 2, argv);
    JS_FreeValue(ctx, argv[0]);
    JS_FreeValue(ctx, argv[1]);
}

static void on_ws_message(SoupWebsocketConnection *conn, gint type,
                          GBytes *message, gpointer data)
{
    WebSocketData *w = data;
    gsize          len = 0;
    const void    *bytes = g_bytes_get_data(message, &len);
    JSContext     *ctx = w->ctx;       /* `w` may not survive the handler */

    if (w->max_size && len > (guint64)w->max_size) {
        GError *big = g_error_new_literal(SOUP_WEBSOCKET_ERROR,
                                          SOUP_WEBSOCKET_CLOSE_TOO_BIG, "");

        soup_websocket_connection_close(conn, SOUP_WEBSOCKET_CLOSE_TOO_BIG, "");
        websocket_emit_error(w, big, 0);
        g_error_free(big);
        return;
    }

    JSValue        b = bta_bytes_new(ctx, bytes, len);
    JSValue        argv[2];

    if (JS_IsException(b))
        return;
    argv[0] = b;
    argv[1] = JS_NewBool(ctx, type == SOUP_WEBSOCKET_DATA_TEXT);
    websocket_emit(w, w->on_message, 2, argv);
    JS_FreeValue(ctx, b);
}

static void on_ws_error(SoupWebsocketConnection *conn, GError *err, gpointer data)
{
    WebSocketData *w = data;

    /*
     * **A connection torn down while it closes is the close, not an error.**
     * Once a close frame has gone or come (CLOSING, or the peer's code is in),
     * the end of the TCP connection is what `OnClosed` reports. On Linux that
     * end is a clean EOF; on Windows the peer's socket is often reset instead,
     * and libsoup raised it: "Error receiving data: Se ha anulado una
     * conexion..." after a client's own `Close()` and after a server's `Stop()`
     * -- red in `testWebSocket` there and never here (2026-11-12). Only I/O
     * errors are taken as the close; a protocol error still says so.
     */
    if (err && err->domain == G_IO_ERROR &&
        (soup_websocket_connection_get_state(conn) == SOUP_WEBSOCKET_STATE_CLOSING ||
         soup_websocket_connection_get_close_code(conn) != 0))
        return;

    websocket_emit_error(w, err, 0);
}

static void on_ws_closed(SoupWebsocketConnection *conn, gpointer data)
{
    WebSocketData *w = data;

    if (w->closed)
        return;

    JSContext  *ctx    = w->ctx;
    JSValue     hold   = JS_DupValue(ctx, w->self);
    int         code   = soup_websocket_connection_get_close_code(conn);
    char       *reason = g_strdup(soup_websocket_connection_get_close_data(conn));

    /* Let go of before it is told: a handler that connects again opens the
     * next connection, which letting go afterwards would close. */
    websocket_close_full(w, false);
    websocket_emit_closed(w, code, reason);
    g_free(reason);
    JS_FreeValue(ctx, hold);
}

static void websocket_connect_signals(WebSocketData *w)
{
    w->sig_message = g_signal_connect(w->conn, "message",
                                      G_CALLBACK(on_ws_message), w);
    w->sig_error   = g_signal_connect(w->conn, "error",
                                      G_CALLBACK(on_ws_error), w);
    w->sig_closed  = g_signal_connect(w->conn, "closed",
                                      G_CALLBACK(on_ws_closed), w);
}

static void on_ws_connect(GObject *src, GAsyncResult *res, gpointer data)
{
    WebSocketJob *job = data;
    WebSocketData *w = job->w;
    GError *err = NULL;
    SoupWebsocketConnection *conn;

    conn = soup_session_websocket_connect_finish(SOUP_SESSION(src), res, &err);
    /* The handshake's answer, read before the message goes: `0` when nothing
     * came back (refused, unresolved, timed out). */
    guint status = !conn && w->msg ? soup_message_get_status(w->msg) : 0;

    g_clear_object(&w->msg);
    g_clear_object(&w->session);

    /* `job` holds the wrapper through both events, and goes last. */
    if (w->closing || w->closed) {
        bool told = w->closed;          /* the runtime is going: nobody to tell */

        g_clear_object(&conn);
        g_clear_error(&err);
        w->connecting = false;
        websocket_close_full(w, false);
        if (!told)
            websocket_emit_closed(w, 0, "");
        websocket_job_free(job);
        return;
    }

    if (!conn) {
        w->connecting = false;
        websocket_close_full(w, false);
        websocket_emit_error(w, err, status);
        g_clear_error(&err);
        /* Unless `OnError` is already connecting again: this end is not that
         * connection's. */
        if (w->closed)
            websocket_emit_closed(w, 0, "");
        websocket_job_free(job);
        return;
    }
    g_clear_error(&err);

    w->conn       = conn;
    w->connecting = false;
    w->open       = true;
    websocket_apply_max(w);
    websocket_connect_signals(w);

    websocket_emit(w, w->on_open, 0, NULL);
    websocket_job_free(job);
}

static JSValue websocket_open(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    WebSocketData *w = websocket_data(this_val);

    if (!w)
        return JS_ThrowTypeError(ctx, "Open: not a WebSocket");
    if (!w->client)
        return JS_ThrowPlainError(ctx, "WebSocket.Open: a server-side connection is already open");
    if (w->connecting || w->open)
        return JS_ThrowPlainError(ctx, w->closing
            ? "WebSocket.Open: it is still closing; open it again from OnClosed"
            : "WebSocket.Open: it is already open");
    if (!w->url || !*w->url)
        return JS_ThrowPlainError(ctx, "WebSocket.Open: Url is empty");
    if (!g_str_has_prefix(w->url, "ws://") && !g_str_has_prefix(w->url, "wss://"))
        return JS_ThrowTypeError(ctx, "WebSocket.Open: Url must start with ws:// or wss://");

    w->session = http_system_session_new();
    w->msg     = soup_message_new("GET", w->url);
    if (!w->session || !w->msg) {
        g_clear_object(&w->session);
        g_clear_object(&w->msg);
        return JS_ThrowPlainError(ctx, "WebSocket.Open: cannot make a session");
    }
    if (JS_IsObject(w->headers)) {
        /* Asked when it was given, and it is the program's object since. */
        if (!http_headers_put(ctx, w->headers, soup_message_get_request_headers(w->msg),
                              "WebSocket.Open")) {
            g_clear_object(&w->session);
            g_clear_object(&w->msg);
            return JS_EXCEPTION;
        }
        http_guard_cookie(w->msg);
    }

    /* It may have been open before. */
    w->closing    = false;
    w->closed     = false;

    w->cancel     = g_cancellable_new();
    w->connecting = true;
    w->keep       = JS_DupValue(ctx, w->self);
    w->in_pending = true;
    websocket_live = g_list_prepend(websocket_live, w);

    WebSocketJob *job = g_new0(WebSocketJob, 1);
    job->w   = w;
    job->ref = JS_DupValue(ctx, w->self);
    websocket_jobs = g_list_prepend(websocket_jobs, job);

    soup_session_websocket_connect_async(w->session, w->msg, w->origin,
                                         w->protocols, G_PRIORITY_DEFAULT,
                                         w->cancel, on_ws_connect, job);
    return JS_DupValue(ctx, this_val);
}

static JSValue websocket_send(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    WebSocketData *w = websocket_data(this_val);
    GBytes  *bytes;
    gboolean text = FALSE;

    if (!w)
        return JS_ThrowTypeError(ctx, "Send: not a WebSocket");
    if (!w->open || w->closing || !w->conn)
        return JS_ThrowPlainError(ctx, "WebSocket.Send: it is not open");
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "WebSocket.Send(data, [text]): needs the data");

    if (JS_IsString(argv[0])) {
        size_t      len = 0;
        const char *str = JS_ToCStringLen(ctx, &len, argv[0]);
        if (!str)
            return JS_EXCEPTION;
        bytes = g_bytes_new(str, len);
        JS_FreeCString(ctx, str);
        text = TRUE;
    } else {
        size_t         len = 0;
        const uint8_t *data = bta_bytes_get(argv[0], &len);
        if (!data)
            return JS_ThrowTypeError(ctx, "WebSocket.Send: expected text or Bytes");
        bytes = g_bytes_new(data, len);
    }
    if (argc > 1 && !JS_IsUndefined(argv[1]))
        text = JS_ToBool(ctx, argv[1]);

    soup_websocket_connection_send_message(w->conn,
        text ? SOUP_WEBSOCKET_DATA_TEXT : SOUP_WEBSOCKET_DATA_BINARY, bytes);
    g_bytes_unref(bytes);
    return JS_DupValue(ctx, this_val);
}

static JSValue websocket_close_method(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv)
{
    WebSocketData *w = websocket_data(this_val);
    int32_t        code = 1000;
    const char    *reason = "";

    if (!w)
        return JS_ThrowTypeError(ctx, "Close: not a WebSocket");
    if (argc > 0 && !JS_IsUndefined(argv[0])) {
        if (!bta_to_int(ctx, argv[0], "WebSocket.Close", &code))
            return JS_EXCEPTION;
        if (code < 1000 || code > 4999)
            return JS_ThrowRangeError(ctx, "WebSocket.Close: code is 1000 to 4999");
    }
    if (argc > 1 && !JS_IsUndefined(argv[1])) {
        if (!JS_IsString(argv[1]))
            return JS_ThrowTypeError(ctx, "WebSocket.Close: reason is text");
        reason = JS_ToCString(ctx, argv[1]);
        if (!reason)
            return JS_EXCEPTION;
    }
    if (w->conn && w->open && !w->closing)
        soup_websocket_connection_close(w->conn, (gushort)code, reason);
    else if (w->connecting && w->cancel)
        g_cancellable_cancel(w->cancel);    /* `on_ws_connect` says OnClosed */
    if (w->connecting || w->open)
        w->closing = true;
    if (argc > 1 && !JS_IsUndefined(argv[1]))
        JS_FreeCString(ctx, reason);
    return JS_DupValue(ctx, this_val);
}

static JSValue websocket_get_url(JSContext *ctx, JSValueConst this_val)
{
    WebSocketData *w = websocket_data(this_val);
    return JS_NewString(ctx, w && w->url ? w->url : "");
}

static JSValue websocket_get_protocol(JSContext *ctx, JSValueConst this_val)
{
    WebSocketData *w = websocket_data(this_val);
    const char *p = w && w->conn ? soup_websocket_connection_get_protocol(w->conn) : NULL;
    return JS_NewString(ctx, p ? p : "");
}

static JSValue websocket_get_headers(JSContext *ctx, JSValueConst this_val)
{
    WebSocketData *w = websocket_data(this_val);

    if (!w || JS_IsUndefined(w->headers) || JS_IsNull(w->headers))
        return JS_NULL;
    return JS_DupValue(ctx, w->headers);
}

static JSValue websocket_get_query(JSContext *ctx, JSValueConst this_val)
{
    WebSocketData *w = websocket_data(this_val);

    if (!w || JS_IsUndefined(w->query) || JS_IsNull(w->query))
        return JS_NULL;
    return JS_DupValue(ctx, w->query);
}

static JSValue websocket_get_origin(JSContext *ctx, JSValueConst this_val)
{
    WebSocketData *w = websocket_data(this_val);
    return JS_NewString(ctx, w && w->origin ? w->origin : "");
}

static JSValue websocket_get_state(JSContext *ctx, JSValueConst this_val)
{
    WebSocketData *w = websocket_data(this_val);
    const char *state = "Closed";

    if (w) {
        if (w->connecting && !w->closing) state = "Connecting";
        else if (w->open && !w->closing) state = "Open";
        else if (w->closing && !w->closed) state = "Closing";
    }
    return JS_NewString(ctx, state);
}

static JSValue websocket_get_opened(JSContext *ctx, JSValueConst this_val)
{
    WebSocketData *w = websocket_data(this_val);
    return JS_NewBool(ctx, w && w->open && !w->closing);
}

static JSValue websocket_get_maxsize(JSContext *ctx, JSValueConst this_val)
{
    WebSocketData *w = websocket_data(this_val);

    if (!w)
        return JS_ThrowTypeError(ctx, "MaxSize: not a WebSocket");
    return JS_NewInt64(ctx, (int64_t)w->max_size);
}

static JSValue websocket_set_maxsize(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    WebSocketData *w = websocket_data(this_val);
    double         d = 0;

    if (!w)
        return JS_ThrowTypeError(ctx, "MaxSize: not a WebSocket");
    if (!bta_to_number(ctx, v, "MaxSize", &d))
        return JS_EXCEPTION;
    if (!(d >= 0))
        return JS_ThrowRangeError(ctx, "MaxSize is a number of bytes, 0 or more");
    w->max_size = d >= 9.0e18 ? 0 : (goffset)d;
    websocket_apply_max(w);
    return JS_UNDEFINED;
}

static JSValue websocket_get_handler(JSContext *ctx, JSValueConst this_val,
                                     JSValueConst *slot)
{
    (void)this_val;
    return JS_DupValue(ctx, *slot);
}

static JSValue websocket_set_handler(JSContext *ctx, JSValueConst this_val,
                                     JSValueConst v, JSValue *slot, const char *who)
{
    (void)this_val;
    if (!JS_IsNull(v) && !JS_IsUndefined(v) && !JS_IsFunction(ctx, v))
        return JS_ThrowTypeError(ctx, "%s: expected a function, or null", who);
    JS_FreeValue(ctx, *slot);
    *slot = JS_IsFunction(ctx, v) ? JS_DupValue(ctx, v) : JS_UNDEFINED;
    return JS_UNDEFINED;
}

#define WS_HANDLER(name, field, who)                                          \
    static JSValue websocket_get_##name(JSContext *ctx, JSValueConst this_val) \
    {                                                                         \
        WebSocketData *w = websocket_data(this_val);                          \
        return w ? websocket_get_handler(ctx, this_val, &w->field) : JS_NULL; \
    }                                                                         \
    static JSValue websocket_set_##name(JSContext *ctx, JSValueConst this_val, \
                                        JSValueConst v)                       \
    {                                                                         \
        WebSocketData *w = websocket_data(this_val);                          \
        if (!w)                                                               \
            return JS_ThrowTypeError(ctx, "%s: not a WebSocket", who);        \
        return websocket_set_handler(ctx, this_val, v, &w->field, who);       \
    }

WS_HANDLER(on_open,    on_open,    "WebSocket.OnOpen")
WS_HANDLER(on_message, on_message, "WebSocket.OnMessage")
WS_HANDLER(on_closed,  on_closed,  "WebSocket.OnClosed")
WS_HANDLER(on_error,   on_error,   "WebSocket.OnError")

static JSValue websocket_construct(JSContext *ctx, JSValueConst new_target,
                                   int argc, JSValueConst *argv)
{
    JSValue obj = JS_NewObjectClass(ctx, websocket_class_id);
    WebSocketData *w;

    if (JS_IsException(obj))
        return obj;
    w = g_new0(WebSocketData, 1);
    w->ctx       = ctx;
    w->self      = obj;
    w->keep      = JS_UNDEFINED;
    w->on_open   = JS_UNDEFINED;
    w->on_message = JS_UNDEFINED;
    w->on_closed = JS_UNDEFINED;
    w->on_error  = JS_UNDEFINED;
    w->headers   = JS_UNDEFINED;
    w->query     = JS_UNDEFINED;
    w->client    = true;
    w->max_size  = HTTP_MAX_SIZE_DEFAULT;
    JS_SetOpaque(obj, w);

    if (argc > 0 && !JS_IsUndefined(argv[0])) {
        if (!JS_IsObject(argv[0])) {
            JS_FreeValue(ctx, obj);
            return JS_ThrowTypeError(ctx, "WebSocket: the options are an object");
        }
        JSPropertyEnum *props = NULL;
        uint32_t        n = 0;

        if (JS_GetOwnPropertyNames(ctx, &props, &n, argv[0],
                                   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }
        for (uint32_t i = 0; i < n; i++) {
            const char *key = JS_AtomToCString(ctx, props[i].atom);
            JSValue     v = JS_GetPropertyStr(ctx, argv[0], key ? key : "");

            if (!key || JS_IsException(v)) {
                JS_FreeCString(ctx, key);
                JS_FreeValue(ctx, v);
                JS_FreePropertyEnum(ctx, props, n);
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
            if (!strcmp(key, "Url") || !strcmp(key, "Origin")) {
                if (!JS_IsString(v)) {
                    JS_ThrowTypeError(ctx, "WebSocket.%s: expected text", key);
                    goto bad;
                }
                const char *s = !strcmp(key, "Url") ? JS_ToCString(ctx, v)
                                                    : http_header_cstring(ctx, v, "WebSocket", key);
                if (!s) goto bad;
                if (!strcmp(key, "Url")) { g_free(w->url); w->url = g_strdup(s); }
                else                     { g_free(w->origin); w->origin = g_strdup(s); }
                JS_FreeCString(ctx, s);
            } else if (!strcmp(key, "Headers")) {
                if (!JS_IsObject(v)) {
                    JS_ThrowTypeError(ctx, "WebSocket.Headers: expected an object");
                    goto bad;
                }
                if (!http_headers_put(ctx, v, NULL, "WebSocket"))
                    goto bad;
                JS_FreeValue(ctx, w->headers);
                w->headers = JS_DupValue(ctx, v);
            } else if (!strcmp(key, "MaxSize")) {
                JSValue set = websocket_set_maxsize(ctx, obj, v);

                if (JS_IsException(set))
                    goto bad;
            } else if (!strcmp(key, "Protocols")) {
                if (!JS_IsArray(v)) {
                    JS_ThrowTypeError(ctx, "WebSocket.Protocols: expected a list");
                    goto bad;
                }
                JSValue lenv = JS_GetPropertyStr(ctx, v, "length");
                int32_t len = 0;
                if (!bta_to_int(ctx, lenv, "WebSocket.Protocols", &len)) {
                    JS_FreeValue(ctx, lenv);
                    goto bad;
                }
                JS_FreeValue(ctx, lenv);
                if (len < 0) { JS_ThrowRangeError(ctx, "WebSocket.Protocols: bad length"); goto bad; }
                g_strfreev(w->protocols);
                w->protocols = g_new0(char *, (gsize)len + 1);
                for (int32_t p = 0; p < len; p++) {
                    JSValue item = JS_GetPropertyUint32(ctx, v, (uint32_t)p);
                    if (!JS_IsString(item)) {
                        JS_FreeValue(ctx, item);
                        JS_ThrowTypeError(ctx, "WebSocket.Protocols: every entry is text");
                        goto bad;
                    }
                    const char *s = http_header_cstring(ctx, item, "WebSocket", "a protocol");
                    JS_FreeValue(ctx, item);
                    if (!s) goto bad;
                    w->protocols[p] = g_strdup(s);
                    JS_FreeCString(ctx, s);
                }
            } else {
                JS_ThrowTypeError(ctx, "WebSocket: no option called '%s'; the options "
                                       "are Url, Origin, Headers, Protocols and MaxSize", key);
                goto bad;
            }
            JS_FreeValue(ctx, v);
            JS_FreeCString(ctx, key);
            continue;
bad:
            JS_FreeValue(ctx, v);
            JS_FreeCString(ctx, key);
            JS_FreePropertyEnum(ctx, props, n);
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }
        JS_FreePropertyEnum(ctx, props, n);
    }
    return obj;
}

static void websocket_finalizer(JSRuntime *rt, JSValue v)
{
    WebSocketData *w = JS_GetOpaque(v, websocket_class_id);

    if (!w)
        return;
    websocket_close_conn(w);
    websocket_server_remove(w);
    JS_FreeValueRT(rt, w->keep);
    JS_FreeValueRT(rt, w->on_open);
    JS_FreeValueRT(rt, w->on_message);
    JS_FreeValueRT(rt, w->on_closed);
    JS_FreeValueRT(rt, w->on_error);
    JS_FreeValueRT(rt, w->headers);
    JS_FreeValueRT(rt, w->query);
    g_strfreev(w->protocols);
    g_free(w->url);
    g_free(w->origin);
    g_free(w);
}

static void websocket_gc_mark(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    WebSocketData *w = JS_GetOpaque(v, websocket_class_id);

    if (!w)
        return;
    /* `keep` is not reported: an open client is in use whatever the program still
     * holds, and reported it was a cycle the collector closed in silence. */
    JS_MarkValue(rt, w->on_open, mark);
    JS_MarkValue(rt, w->on_message, mark);
    JS_MarkValue(rt, w->on_closed, mark);
    JS_MarkValue(rt, w->on_error, mark);
    JS_MarkValue(rt, w->headers, mark);
    JS_MarkValue(rt, w->query, mark);
}

static JSValue websocket_headers_from(JSContext *ctx, SoupServerMessage *msg)
{
    JSValue obj = JS_NewObject(ctx);
    SoupMessageHeadersIter it;
    const char *name;
    const char *value;

    if (JS_IsException(obj))
        return obj;
    soup_message_headers_iter_init(&it, soup_server_message_get_request_headers(msg));
    while (soup_message_headers_iter_next(&it, &name, &value)) {
        char *lower = g_ascii_strdown(name, -1);

        JS_SetPropertyStr(ctx, obj, lower, JS_NewString(ctx, value));
        g_free(lower);
    }
    return obj;
}

static JSValue websocket_query_from(JSContext *ctx, SoupServerMessage *msg)
{
    JSValue obj = JS_NewObject(ctx);
    GUri *uri = soup_server_message_get_uri(msg);
    const char *query = uri ? g_uri_get_query(uri) : NULL;

    if (JS_IsException(obj))
        return obj;
    if (query && *query) {
        GHashTable *params = g_uri_parse_params(query, -1, "&",
                                                G_URI_PARAMS_WWW_FORM, NULL);

        if (params) {
            GHashTableIter it;
            gpointer k;
            gpointer v;

            g_hash_table_iter_init(&it, params);
            while (g_hash_table_iter_next(&it, &k, &v))
                JS_SetPropertyStr(ctx, obj, (const char *)k, JS_NewString(ctx, (const char *)v));
            g_hash_table_unref(params);
        }
    }
    return obj;
}

static JSValue websocket_server_new(JSContext *ctx, HttpServerData *s,
                                    SoupWebsocketConnection *conn, const char *path,
                                    SoupServerMessage *msg)
{
    JSValue obj = JS_NewObjectClass(ctx, websocket_class_id);
    WebSocketData *w;

    if (JS_IsException(obj))
        return obj;
    w = g_new0(WebSocketData, 1);
    w->ctx       = ctx;
    w->self      = obj;
    w->keep      = JS_UNDEFINED;
    w->on_open   = JS_UNDEFINED;
    w->on_message = JS_UNDEFINED;
    w->on_closed = JS_UNDEFINED;
    w->on_error  = JS_UNDEFINED;
    w->headers   = JS_UNDEFINED;
    w->query     = JS_UNDEFINED;
    w->url       = g_strdup(path ? path : "");
    w->origin    = g_strdup(soup_websocket_connection_get_origin(conn));
    w->client    = false;
    w->open      = true;
    w->conn      = g_object_ref(conn);
    w->server    = s;
    w->max_size  = s->max_body;
    JS_SetOpaque(obj, w);
    websocket_apply_max(w);

    w->headers = websocket_headers_from(ctx, msg);
    w->query   = websocket_query_from(ctx, msg);
    if (JS_IsException(w->headers) || JS_IsException(w->query)) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }

    if (!s->ws_clients)
        s->ws_clients = g_ptr_array_new();
    JSValue *slot = g_new(JSValue, 1);
    *slot = JS_DupValue(ctx, obj);
    g_ptr_array_add(s->ws_clients, slot);
    websocket_connect_signals(w);
    return obj;
}

static void websocket_server_close_all(HttpServerData *s)
{
    if (!s->ws_clients)
        return;
    while (s->ws_clients->len) {
        JSValue *slot = g_ptr_array_index(s->ws_clients, 0);
        WebSocketData *w = JS_GetOpaque(*slot, websocket_class_id);

        g_ptr_array_remove_index(s->ws_clients, 0);
        if (w) {
            w->server = NULL;
            websocket_close_conn(w);
        }
        JS_FreeValue(s->ctx, *slot);
        g_free(slot);
    }
}

static const JSClassDef websocket_def = {
    "WebSocket",
    .finalizer = websocket_finalizer,
    .gc_mark   = websocket_gc_mark,
};

/* type WebSocket */
static const JSCFunctionListEntry websocket_props[] = {
    /* Url
     *   the `ws://` or `wss://` address the client opens; a server-side
     *   connection answers the path it arrived on
     */
    JS_CGETSET_DEF("Url", websocket_get_url, NULL),
    /* Protocol
     *   the subprotocol the handshake agreed on, `""` when there is none
     */
    JS_CGETSET_DEF("Protocol", websocket_get_protocol, NULL),
    /* Headers
     *   the handshake's request headers on a server-side connection, lower-case
     *   like `req.Headers`; the constructor's `Headers`, or `null`, on a client
     */
    JS_CGETSET_DEF("Headers", websocket_get_headers, NULL),
    /* Query
     *   the query parameters the upgrade arrived with, on a server-side
     *   connection; `null` on a client
     */
    JS_CGETSET_DEF("Query", websocket_get_query, NULL),
    /* Origin
     *   the `Origin` the client sent on a server-side connection, or the one
     *   the constructor set on a client; `""` when there is none
     */
    JS_CGETSET_DEF("Origin", websocket_get_origin, NULL),
    /* MaxSize -> number
     *   bytes a message that arrives may hold, `0` for no ceiling: **256 MiB**
     *   on a client, which takes it as an option too, and the server's
     *   `MaxBody` on its side. A longer one is `OnError` with `Kind`
     *   `"TooLarge"`, and the connection ends. Some builds of libsoup 3.6
     *   take 128 KiB from a client and cannot be told otherwise: there a
     *   server's connection answers `131072`, whatever it was given
     */
    JS_CGETSET_DEF("MaxSize", websocket_get_maxsize, websocket_set_maxsize),
    /* State
     *   `"Connecting"`, `"Open"`, `"Closing"` or `"Closed"`
     */
    JS_CGETSET_DEF("State", websocket_get_state, NULL),
    /* IsOpen
     *   whether it can `Send` now. Was `Opened`, which reads as *was opened*;
     *   `IsOpen` is the one word for the state, as on a `SerialPort`
     */
    JS_CGETSET_DEF("IsOpen", websocket_get_opened, NULL),
    /* OnOpen
     *   assign `() => …`: the handshake finished and `Send` is allowed. On a
     *   server-side connection the handler itself is the open event
     */
    JS_CGETSET_DEF("OnOpen", websocket_get_on_open, websocket_set_on_open),
    /* OnMessage
     *   assign `(bytes, isText) => …`: one message; `isText` is the frame's
     *   type, not a guess from the bytes
     */
    JS_CGETSET_DEF("OnMessage", websocket_get_on_message, websocket_set_on_message),
    /* OnClosed
     *   assign `(code, reason) => …`: the connection ended, from either side
     *   or before it was made -- a `Close` while it connects, an `Open` that
     *   failed. `code` is `0` when no close frame said one. The socket may
     *   `Open` again from here
     */
    JS_CGETSET_DEF("OnClosed", websocket_get_on_closed, websocket_set_on_closed),
    /* OnError
     *   assign `(err) => …` with `{ Message, Kind, Status }`; a fatal error is
     *   followed by `OnClosed`. `Kind` is `"Dns"`, `"Refused"`, `"Timeout"`,
     *   `"NotAllowed"`, `"Tls"`, `"Handshake"` (the server did not switch:
     *   `Status` is what it answered instead, `401` from its gate for one),
     *   `"Protocol"` (a broken frame once open), `"TooLarge"` (a message past
     *   `MaxSize`) or `"Error"`; `Status` is `0`
     *   when no answer came
     */
    JS_CGETSET_DEF("OnError", websocket_get_on_error, websocket_set_on_error),
    /* Open()
     *   connect a client, again if it was closed: the same address and the
     *   same handlers. Answers the socket
     */
    JS_CFUNC_DEF("Open", 0, websocket_open),
    /* Send(data, [text])
     *   one message: text or `Bytes`; `text` overrides the type the value
     *   implies. Answers the socket
     */
    JS_CFUNC_DEF("Send", 2, websocket_send),
    /* Close([code], [reason])
     *   start the close handshake, code `1000` by default; answers the socket
     */
    JS_CFUNC_DEF("Close", 2, websocket_close_method),
};

static void websocket_init(JSContext *ctx, JSValue global)
{
    JSRuntime *rt = JS_GetRuntime(ctx);
    JSValue proto, ctor;

    JS_NewClassID(rt, &websocket_class_id);
    JS_NewClass(rt, websocket_class_id, &websocket_def);
    proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, proto, websocket_props, G_N_ELEMENTS(websocket_props));
    bta_retire_properties(ctx, proto, "WebSocket");
    JS_SetClassProto(ctx, websocket_class_id, proto);
    ctor = JS_NewCFunction2(ctx, websocket_construct, "WebSocket", 0,
                            JS_CFUNC_constructor, 0);
    JS_SetConstructor(ctx, ctor, proto);
    JS_SetPropertyStr(ctx, global, "WebSocket", ctor);
}

static JSValue websocket_worker_construct(JSContext *ctx, JSValueConst new_target,
                                          int argc, JSValueConst *argv)
{
    return JS_ThrowPlainError(ctx, "WebSocket: a Task worker has no main loop, "
                                   "so there is nothing to deliver the messages to");
}

/* --------------------------------------------------------- WebSocket server */

static void on_server_websocket(SoupServer *server, SoupServerMessage *msg,
                                const char *path, SoupWebsocketConnection *conn,
                                gpointer data)
{
    HttpServerData *s = data;
    JSContext *ctx = s->ctx;
    JSValue ws, fn, r;

    if (!JS_IsFunction(ctx, s->ws_handler)) {
        soup_websocket_connection_close(conn, 1000, "");
        return;
    }
    if (s->ws_keepalive > 0)
        soup_websocket_connection_set_keepalive_interval(conn, s->ws_keepalive);
    ws = websocket_server_new(ctx, s, conn, path, msg);
    if (JS_IsException(ws))
        return;
    fn = JS_DupValue(ctx, s->ws_handler);
    /* The handler may stop the server inside soup's own call: counted as
     * `on_server_request` counts itself, so the stop waits for this to return
     * and the server holds itself until then. */
    s->in_handler++;
    r = JS_Call(ctx, fn, JS_UNDEFINED, 1, &ws);
    if (JS_IsException(r))
        bta_dump_error(ctx);
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, ws);
    bta_drain_jobs(JS_GetRuntime(ctx));
    s->in_handler--;
}

static JSClassID http_server_class_id;
/* Every live server: what teardown disconnects the listening ones from. A
 * finalizer is too late for that -- the port would outlive the program by
 * however long the wrappers take to die. A client needs no such list, since
 * nothing it holds is owed to anybody outside the process. */
static GList *http_servers;

/*
 * One request as the handler sees it.
 *
 * **Held, it outlives its handler** (`req.Hold()`): the message is paused when
 * the handler returns unanswered and kept, with our reference, until `Answer`
 * unpauses it, the deadline answers 503, the client goes away (`disconnected`),
 * or the wrapper is finalised -- which answers 500, so a request the program
 * dropped is a refusal the client hears and never a connection left open. Each
 * of those ends it through `http_req_release`, which is the one place the
 * reference, the signal and the timer go.
 */
typedef struct {
    SoupServerMessage *msg;  /* our ref while the handler runs or while held */
    SoupServer        *server; /* our ref: whose answer it is, once sent late */
    bool               answered;
    bool               dispatching; /* its handler is on the stack */
    bool               held;        /* Hold() was asked */
    bool               gone;        /* held, and ended without our Answer */
    int                hold_ms;     /* the deadline; 0 waits for ever */
    guint              deadline;    /* that timer, while paused */
    gulong             gone_id;     /* `disconnected`, while paused */
} HttpReqData;

/*
 * **What a `Stop` waits for is its own server's**: a handler of its own on the
 * stack (`in_handler`, nested loops included) and an answer of its own given
 * after the handler and still being written -- or the disconnect cuts the
 * answer that was just unpaused.
 *
 * Both were global counters, "because the counter is decremented after a call
 * that may have freed the server". It cannot: a listening server holds itself
 * (`keep`) and lets go once both are zero. What the global cost was every other
 * server's traffic: a program with an API and a webhook that stopped one while
 * the other streamed a slow answer kept the stopped one `Running`, its port or
 * socket held, until somebody else's client finished reading -- found as the
 * Unix-socket test failing one run in a few under the whole suite (2026-12-01).
 *
 * The late answers are counted on the `SoupServer` they go out through, which
 * each one holds a reference to until soup is done with it.
 */
#define HTTP_LATE_KEY   "bta-http-late"        /* on a message: its server, ref'd */
#define HTTP_LATE_COUNT "bta-http-late-count"  /* on a server: answers in flight */

static int http_late_count(SoupServer *server)
{
    return server ? GPOINTER_TO_INT(g_object_get_data(G_OBJECT(server), HTTP_LATE_COUNT))
                  : 0;
}

static void http_late_add(SoupServer *server, int delta)
{
    g_object_set_data(G_OBJECT(server), HTTP_LATE_COUNT,
                      GINT_TO_POINTER(http_late_count(server) + delta));
}

static JSClassID http_request_class_id;

static HttpServerData *http_server_data(JSValueConst v)
{
    return JS_GetOpaque(v, http_server_class_id);
}

static HttpReqData *http_req_data(JSValueConst v)
{
    return JS_VALUE_GET_TAG(v) == JS_TAG_OBJECT
        ? JS_GetOpaque(v, http_request_class_id) : NULL;
}

/* On the `SoupServer`: the struct it answers for, or nothing once that went. */
#define HTTP_SERVER_OWNER "bta-server-owner"

/* The server stops answering for the struct. **On every road that lets go of
 * `s->server`**: a request half read holds the server past ours. */
static void http_server_disown(HttpServerData *s)
{
    g_signal_handlers_disconnect_by_data(s->server, s);
    g_object_set_data(G_OBJECT(s->server), HTTP_SERVER_OWNER, NULL);
}

/* A server that is not listening: one that is holds itself, and `Stop` or the
 * program's end let go of it after disconnecting. */
static void http_server_free(JSRuntime *rt, HttpServerData *s)
{
    if (!s)
        return;
    if (s->stop_idle) {
        g_source_remove(s->stop_idle);
        s->stop_idle = 0;
    }
    http_servers = g_list_remove(http_servers, s);
    websocket_server_close_all(s);

    if (s->auth_domain)
        g_object_unref(s->auth_domain);
    if (s->server) {         /* a `Start` that failed half way */
        http_server_disown(s);
        g_object_unref(s->server);
    }
    JS_FreeValueRT(rt, s->handler);
    JS_FreeValueRT(rt, s->ws_handler);
    if (s->ws_clients)
        g_ptr_array_free(s->ws_clients, TRUE);
    g_strfreev(s->ws_protocols);
    g_free(s->ws_origin);
    g_free(s->url);
    if (s->unix_bound && s->unix_path)
        g_unlink(s->unix_path);
    g_free(s->unix_path);
    g_free(s->server_name);
    g_free(s->tls_cert);
    g_free(s->tls_key);
    g_free(s->tls_client_ca);
    g_clear_object(&s->tls_db);
    if (s->allow)
        g_strfreev(s->allow);
    if (s->allow_masks)
        g_ptr_array_unref(s->allow_masks);
    g_free(s->auth_realm);
    if (s->auth_users)
        g_hash_table_unref(s->auth_users);
    g_free(s);
}

/* The gate's answer: the Users table rides with the domain and dies with it. */
static gboolean on_server_auth(SoupAuthDomain *domain, SoupServerMessage *msg,
                               const char *username, const char *password, gpointer data)
{
    GHashTable *users = data;
    const char *want = (username && users) ? g_hash_table_lookup(users, username) : NULL;

    (void)domain;
    (void)msg;
    return want && !strcmp(want, password ? password : "");
}

/* (Re)builds the live gate from the current config: called at Start and
 * whenever Auth is assigned while running, so a gate always answers for
 * what the object holds now. A stopped server keeps no domain. */
static void http_server_apply_auth(HttpServerData *s)
{
    if (s->auth_domain) {
        if (s->server)
            soup_server_remove_auth_domain(s->server, s->auth_domain);
        g_object_unref(s->auth_domain);
        s->auth_domain = NULL;
    }
    if (s->server && s->running && s->auth_realm && s->auth_users) {
        SoupAuthDomain *domain =
            soup_auth_domain_basic_new("realm", s->auth_realm, NULL);

        /* A domain covers no path until told: the gate is the whole server. */
        soup_auth_domain_add_path(domain, "/");
        soup_auth_domain_basic_set_auth_callback(
            domain, on_server_auth,
            g_hash_table_ref(s->auth_users), (GDestroyNotify)g_hash_table_unref);
        soup_server_add_auth_domain(s->server, domain);
        /* Ours to keep whether or not the server takes its own: dropping it
         * here would leave the gate on borrowed memory under one convention
         * and leak it under the other. */
        s->auth_domain = g_object_ref(domain);
        g_object_unref(domain);
    }
}

static void http_server_finalizer(JSRuntime *rt, JSValue v)
{
    HttpServerData *s = JS_GetOpaque(v, http_server_class_id);

    http_server_free(rt, s);
}

/* The handler is a strong reference in an opaque slot, and the shape every
 * server is written in closes over the server itself (`srv.Request = (req)
 * => { ... srv ... }`). Without this that pair is an uncollectable cycle that
 * nothing can reach and nothing can free. `keep` is not reported: a listening
 * server is in use whatever the program still holds. */
static void http_server_gc_mark(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    HttpServerData *s = JS_GetOpaque(v, http_server_class_id);

    if (!s)
        return;
    JS_MarkValue(rt, s->handler, mark);
    JS_MarkValue(rt, s->ws_handler, mark);
    for (guint i = 0; s->ws_clients && i < s->ws_clients->len; i++) {
        JSValue *slot = g_ptr_array_index(s->ws_clients, i);

        JS_MarkValue(rt, *slot, mark);
    }
}

/* The answer of a held request has been handed to soup, and is in flight
 * until the message finishes or its connection goes -- whichever comes first,
 * counted once. Connected with no data, so nothing here outlives a wrapper. */
static void http_late_done(SoupServerMessage *msg, gpointer data)
{
    SoupServer *server = g_object_get_data(G_OBJECT(msg), HTTP_LATE_KEY);

    (void)data;
    if (server) {
        /* Counted down before the key goes: clearing it drops the message's
         * reference, which may be the last one on the server. */
        http_late_add(server, -1);
        g_object_set_data(G_OBJECT(msg), HTTP_LATE_KEY, NULL);
    }
}

/*
 * Everything a request holds, let go: the timer, the `disconnected` handler
 * and our reference. **The one exit**, for every way a request ends -- the
 * handler's return, `Answer`, the deadline, the client leaving, the finaliser
 * -- so no branch can forget one of the three.
 */
static void http_req_release(HttpReqData *r)
{
    if (r->deadline) {
        g_source_remove(r->deadline);
        r->deadline = 0;
    }
    if (r->msg && r->gone_id) {
        g_signal_handler_disconnect(r->msg, r->gone_id);
        r->gone_id = 0;
    }
    g_clear_object(&r->msg);
    g_clear_object(&r->server);
}

/* A paused message answered and sent on its way: unpaused, counted in flight
 * until soup says it is done, and let go. The status and body are already on
 * it. */
static void http_req_send_late(HttpReqData *r)
{
    SoupServerMessage *msg = r->msg;

    g_object_set_data_full(G_OBJECT(msg), HTTP_LATE_KEY, g_object_ref(r->server),
                           g_object_unref);
    http_late_add(r->server, 1);
    g_signal_connect(msg, "finished", G_CALLBACK(http_late_done), NULL);
    g_signal_connect(msg, "disconnected", G_CALLBACK(http_late_done), NULL);
    soup_server_message_unpause(msg);
    http_req_release(r);
}

/* The runtime's own answer to a held request nobody answered: a status and a
 * sentence, sent, and the request ended for the program -- a later `Answer`
 * says false. */
static void http_req_refuse_late(HttpReqData *r, guint status, const char *text)
{
    soup_server_message_set_status(r->msg, status, NULL);
    soup_server_message_set_response(r->msg, "text/plain", SOUP_MEMORY_COPY,
                                     text, strlen(text));
    r->gone = true;
    http_req_send_late(r);
}

static gboolean http_req_deadline(gpointer data)
{
    HttpReqData *r = data;
    char         text[96];

    r->deadline = 0;
    if (r->msg && !r->answered) {
        g_snprintf(text, sizeof text, "no answer within %d ms", r->hold_ms);
        http_req_refuse_late(r, SOUP_STATUS_SERVICE_UNAVAILABLE, text);
    }
    return G_SOURCE_REMOVE;
}

/* The connection went while the request was held -- the server stopped, or
 * soup saw the client leave -- so there is nothing to send to: the request ends
 * here and a later `Answer` says false. **A paused message reads nothing**, so
 * a client that merely closed its end is not seen until the answer is written
 * (measured: a client's 150 ms timeout, and the late `Answer` still `true`). */
static void http_req_gone(SoupServerMessage *msg, gpointer data)
{
    HttpReqData *r = data;

    (void)msg;
    r->gone = true;
    http_req_release(r);
}

static void http_req_finalizer(JSRuntime *rt, JSValue v)
{
    HttpReqData *r = JS_GetOpaque(v, http_request_class_id);

    (void)rt;
    if (!r)
        return;
    /*
     * **A held request the program let go of is answered here**, with the
     * `500` a handler that forgot to answer gets: otherwise the client would
     * wait out the deadline -- or for ever, with `Hold(0)` -- for an answer
     * nothing can give any more. Only soup is called, no JavaScript.
     */
    if (r->msg && r->held && !r->answered && !r->dispatching)
        http_req_refuse_late(r, SOUP_STATUS_INTERNAL_SERVER_ERROR,
                             "the request was dropped without an answer");
    http_req_release(r);
    g_free(r);
}

typedef struct {
    JSContext *ctx;
    JSValue    obj;
} HttpServerHeadersWalk;

static void http_server_header_foreach(const char *name, const char *value, gpointer data)
{
    HttpServerHeadersWalk *w = data;
    char                  *lower = g_ascii_strdown(name, -1);

    JS_SetPropertyStr(w->ctx, w->obj, lower, JS_NewString(w->ctx, value ? value : ""));
    g_free(lower);
}

static void http_server_query_foreach(gpointer key, gpointer value, gpointer data)
{
    HttpServerHeadersWalk *w = data;

    JS_SetPropertyStr(w->ctx, w->obj, (const char *)key,
                      JS_NewString(w->ctx, value ? (const char *)value : ""));
}

/* The client's body rules, both directions: text, Bytes, or an object that
 * serialises canonical with application/json. */
static bool http_answer_bytes(JSContext *ctx, JSValueConst body, JSValueConst opts,
                              const char **ctype_out, char **ctype_free, const char *who,
                              GBytes **out)
{
    *ctype_out = NULL;
    *ctype_free = NULL;
    *out = NULL;

    if (JS_IsUndefined(body) || JS_IsNull(body))
        return true;
    return http_body_bytes(ctx, body, opts, ctype_out, ctype_free, who, out);
}

static JSValue http_request_answer(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    HttpReqData *r = http_req_data(this_val);
    int32_t      status = 0;
    JSValueConst body = JS_UNDEFINED;
    JSValueConst opts = JS_UNDEFINED;
    const char  *ctype = NULL;
    char        *ctype_free = NULL;
    GBytes      *b = NULL;

    if (!r)
        return JS_ThrowTypeError(ctx, "Answer: the request already ended");
    if (r->answered)
        return JS_ThrowTypeError(ctx, "Answer: the request was already answered");
    if (!r->msg) {
        /* Held, and the client left or the deadline answered first: an
         * ordinary outcome of answering later, said with `false` and not a
         * throw. The arguments are not even read -- there is nowhere to send
         * them. */
        if (r->held && r->gone)
            return JS_FALSE;
        return JS_ThrowTypeError(ctx, "Answer: the request already ended");
    }
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Answer(status, [body], [options]): needs a status");
    if (!bta_to_int(ctx, argv[0], "Answer", &status))
        return JS_EXCEPTION;
    if (status < 100 || status > 599)
        return JS_ThrowRangeError(ctx, "Answer: %d is not a status", status);
    /* Positional, so a JSON body never reads as options: the second argument
     * is always the body, the third always the options (explicit undefined
     * for headers without a body, forgiven like everywhere else). */
    if (argc > 1)
        body = argv[1];
    if (argc > 2) {
        if (JS_IsUndefined(argv[2]) || JS_IsNull(argv[2])) {
            /* headers without a body */
        } else if (JS_IsObject(argv[2]) && !JS_IsArray(argv[2]) &&
                   !JS_IsFunction(ctx, argv[2])) {
            opts = argv[2];
        } else {
            return JS_ThrowTypeError(ctx,
                "Answer: the third argument is the options object");
        }
    }
    if (argc > 3)
        return JS_ThrowTypeError(ctx, "Answer: too many arguments");
    if (!bta_options_refuse(ctx, opts, "HttpRequest", "Answer"))
        return JS_EXCEPTION;

    if (!http_answer_bytes(ctx, body, opts, &ctype, &ctype_free, "Answer", &b))
        return JS_EXCEPTION;

    if (JS_IsObject(opts)) {
        JSValue hv = JS_GetPropertyStr(ctx, opts, "Headers");

        if (!JS_IsUndefined(hv) && !JS_IsNull(hv)) {
            if (!JS_IsObject(hv) || JS_IsArray(hv) || JS_IsFunction(ctx, hv)) {
                JS_FreeValue(ctx, hv);
                if (b)
                    g_bytes_unref(b);
                g_free(ctype_free);
                return JS_ThrowTypeError(ctx, "Answer: Headers must be an object");
            }
            if (!http_headers_put(ctx, hv, soup_server_message_get_response_headers(r->msg),
                                  "Answer")) {
                JS_FreeValue(ctx, hv);
                if (b)
                    g_bytes_unref(b);
                g_free(ctype_free);
                return JS_EXCEPTION;
            }
        }
        JS_FreeValue(ctx, hv);
    }

    /* Read after the headers went on and before the body overwrites it: the
     * answer follows the request's rule, a named type beating an inferred
     * one. */
    char *declared_ct = http_declared_type(soup_server_message_get_response_headers(r->msg));

    soup_server_message_set_status(r->msg, (guint)status, NULL);
    if (b) {
        gsize        blen = 0;
        const void  *bdata = g_bytes_get_data(b, &blen);

        soup_server_message_set_response(r->msg,
                                         ctype ? ctype : "application/octet-stream",
                                         SOUP_MEMORY_COPY, bdata, blen);
        g_bytes_unref(b);
        if (!ctype_free)
            http_keep_declared_type(
                soup_server_message_get_response_headers(r->msg), declared_ct);
    }
    g_free(ctype_free);
    g_free(declared_ct);
    r->answered = true;
    /* After its handler, the message is paused and ours: this is the answer
     * that wakes it. Inside the handler soup sends it when the handler
     * returns, as it always has. */
    if (r->held && !r->dispatching)
        http_req_send_late(r);
    return JS_TRUE;
}

/*
 * `req.Hold([timeout])`: this request is answered later.
 *
 * Only inside its handler, which is the one moment the decision can be made:
 * after the return the runtime has already answered 500. The handler stores
 * what this returns -- the request itself -- and answers through it from a
 * callback: a `Task`'s `Done`, an `Exec`'s exit, another `Http` reply. Not a
 * promise and not a return value the runtime waits on: one `Answer`, later.
 */
static JSValue http_request_hold(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    HttpReqData *r  = http_req_data(this_val);
    int32_t      ms = 30000;

    if (!r || !r->msg || !r->dispatching)
        return JS_ThrowTypeError(ctx, "Hold: only inside the handler, before it returns");
    if (r->answered)
        return JS_ThrowTypeError(ctx, "Hold: the request was already answered");
    if (r->held)
        return JS_ThrowTypeError(ctx, "Hold: the request is already held");
    if (argc > 1)
        return JS_ThrowTypeError(ctx, "Hold([timeout]): too many arguments");
    if (argc > 0 && !JS_IsUndefined(argv[0])) {
        if (!bta_to_int(ctx, argv[0], "Hold", &ms))
            return JS_EXCEPTION;
        if (ms < 0)
            return JS_ThrowRangeError(ctx, "Hold: %d is negative", ms);
    }
    r->held    = true;
    r->hold_ms = ms;
    return JS_DupValue(ctx, this_val);
}

static JSValue http_request_multipart(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv)
{
    HttpReqData        *r = http_req_data(this_val);
    SoupMessageHeaders *hds;
    SoupMessageBody    *bd;
    GBytes             *flat = NULL;
    GBytes             *input;
    SoupMultipart      *parsed;
    JSValue             proto;
    JSValue             obj;
    HttpMultipart      *m;

    if (!r || !r->msg)
        return JS_ThrowTypeError(ctx, "Multipart: the request already ended");
    hds = soup_server_message_get_request_headers(r->msg);
    bd = soup_server_message_get_request_body(r->msg);
    if (bd)
        flat = soup_message_body_flatten(bd);
    /* new_from_message wants bytes even when there are none to parse. */
    input = flat ? flat : g_bytes_new("", 0);
    parsed = soup_multipart_new_from_message(hds, input);
    if (!parsed) {
        g_bytes_unref(input);
        return JS_ThrowTypeError(ctx, "Multipart: not a multipart request");
    }
    proto = JS_GetClassProto(ctx, http_multipart_class_id);
    obj = JS_NewObjectProtoClass(ctx, proto, http_multipart_class_id);
    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj)) {
        soup_multipart_free(parsed);
        g_bytes_unref(input);
        return obj;
    }
    m = g_new0(HttpMultipart, 1);
    m->mp = parsed;
    m->flat = input;
    JS_SetOpaque(obj, m);
    return obj;
}

/* type HttpRequest */
static const JSCFunctionListEntry http_request_props[] = {
    /* Answer(status, [body], [options]) -> boolean
     *   `body` follows the client's rules — an object serialises as canonical
     *   JSON — and `opts` carries `Headers` and `ContentType`. **The second
     *   argument is always the body and the third always the options**.
     *   Answers `true`; **`false` for a held request that already ended** —
     *   the deadline answered first, or the server stopped — since answering
     *   after that is an ordinary outcome. **A client that closed its end is
     *   noticed only when the answer is written**, so `true` means handed to
     *   the connection, not read. A second `Answer` throws
     *   @options Headers, ContentType
     */
    JS_CFUNC_DEF("Answer", 3, http_request_answer),
    /* Hold([timeout]) -> HttpRequest
     *   **answer this request later**: asked inside the handler, it lets the
     *   handler return without the `500` an unanswered request gets, and
     *   hands back the request to `Answer` from a callback — a `Task`'s
     *   `Done`, an `Exec`'s exit, another `Http` reply. **Gives up after 30 s
     *   with `503`**; `timeout` is in milliseconds and `0` waits for ever. A
     *   held request the program lets go of unanswered is answered `500`, and
     *   one whose server stops ends there. Only inside the handler, once
     */
    JS_CFUNC_DEF("Hold", 1, http_request_hold),
    /* Multipart() -> Multipart
     *   the upload parsed: a `Multipart` to read with `Part(index)`, or to
     *   re-post. **Refused on a plain body**
     */
    JS_CFUNC_DEF("Multipart", 0, http_request_multipart),
};

/* `413` with the limit in the body: the one sentence both refusal points
 * share, and the answer a client can read. */
static void http_server_too_large(HttpServerData *s, SoupServerMessage *msg)
{
    char said[128];

    g_snprintf(said, sizeof said,
               "the request body is larger than MaxBody (%d bytes)", s->max_body);
    soup_server_message_set_status(msg, SOUP_STATUS_REQUEST_ENTITY_TOO_LARGE, NULL);
    soup_server_message_set_response(msg, "text/plain", SOUP_MEMORY_COPY,
                                     said, strlen(said));
}

/*
 * **`MaxBody` is decided before the body is read.** soup calls the handler only
 * once the whole body is in memory, so a check there is a check after the
 * damage: `on_server_headers` runs on the headers. A declared length past the
 * limit is answered `413` there, and soup then skips the body (and sends no
 * `100 Continue`). A body with no length (chunked) is counted as it arrives
 * and, once past the limit, no longer kept -- the bytes are read and dropped,
 * and the handler answers `413` on the mark left on the message.
 */
#define HTTP_BODY_SEEN "bta-body-seen"
#define HTTP_BODY_OVER "bta-body-over"

static void on_server_chunk(SoupServerMessage *msg, GBytes *chunk, gpointer data)
{
    goffset limit = GPOINTER_TO_SIZE(data);
    goffset seen  = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(msg), HTTP_BODY_SEEN));

    seen += (goffset)g_bytes_get_size(chunk);
    g_object_set_data(G_OBJECT(msg), HTTP_BODY_SEEN, GSIZE_TO_POINTER((gsize)seen));
    if (seen > limit && !g_object_get_data(G_OBJECT(msg), HTTP_BODY_OVER)) {
        SoupMessageBody *body = soup_server_message_get_request_body(msg);

        g_object_set_data(G_OBJECT(msg), HTTP_BODY_OVER, GINT_TO_POINTER(1));
        soup_message_body_set_accumulate(body, FALSE);
        soup_message_body_truncate(body);
    }
}

/* Whether `Allow` lets this peer in; one it does not has its `403` set. */
static bool http_server_admits(HttpServerData *s, SoupServerMessage *msg)
{
    if (!s->allow && !s->allow_masks)
        return true;

    const char *remote = soup_server_message_get_remote_host(msg);
    bool        ok = false;

    for (char **a = s->allow; a && *a && !ok; a++)
        ok = !strcmp(*a, remote ? remote : "");

    if (!ok && s->allow_masks && remote && *remote) {
        GInetAddress *addr = g_inet_address_new_from_string(remote);

        for (guint i = 0; addr && i < s->allow_masks->len && !ok; i++)
            ok = g_inet_address_mask_matches(g_ptr_array_index(s->allow_masks, i), addr);
        g_clear_object(&addr);
    }
    if (!ok) {
        soup_server_message_set_status(msg, 403, NULL);
        soup_server_message_set_response(msg, "text/plain", SOUP_MEMORY_STATIC,
                                         "forbidden", 9);
    }
    return ok;
}

/*
 * The gate, on the headers: `Allow`, then what `Auth` said, then `MaxBody`.
 *
 * **On the message's own `got-headers` and not in soup's early handler**: with
 * an auth domain soup never calls that one, whether the password was right or
 * not, so a server with `Auth` read any body into memory and let a peer outside
 * `Allow` open a `WebSocket`. soup's own handler is connected first, so an
 * `Auth` refusal is already in the status here.
 *
 * And not only in `on_server_request`, which a server with a `WebSocket`
 * handler and no `Request` never installs. A status set this early ends the
 * request before any handler or upgrade.
 */
static void on_server_headers(SoupServerMessage *msg, gpointer server)
{
    /* Asked of the server and not carried: the struct may go while a client is
     * still writing its headers. */
    HttpServerData  *s    = g_object_get_data(G_OBJECT(server), HTTP_SERVER_OWNER);
    SoupMessageBody *body = soup_server_message_get_request_body(msg);

    if (!s) {
        soup_message_body_set_accumulate(body, FALSE);
        soup_server_message_set_status(msg, SOUP_STATUS_NOT_FOUND, NULL);
        return;
    }
    if (!http_server_admits(s, msg)) {
        /* Nobody outside `Allow` is asked for a password. */
        soup_message_headers_remove(soup_server_message_get_response_headers(msg),
                                    "WWW-Authenticate");
        soup_message_body_set_accumulate(body, FALSE);
        return;
    }
    /* Refused already, by `Auth`: the `401` stands -- a `413` would tell the
     * limit to a stranger -- and what follows is read and not kept. */
    if (soup_server_message_get_status(msg) != 0) {
        soup_message_body_set_accumulate(body, FALSE);
        return;
    }
    if (s->max_body <= 0)
        return;

    goffset declared = soup_message_headers_get_content_length(
        soup_server_message_get_request_headers(msg));

    if (declared > (goffset)s->max_body) {
        http_server_too_large(s, msg);
        return;
    }
    g_signal_connect(msg, "got-chunk", G_CALLBACK(on_server_chunk),
                     GSIZE_TO_POINTER((gsize)s->max_body));
}

/* A client certificate the `tls-database` could verify is accepted; one it
 * could not is refused. Without this the server asks for a certificate and
 * then rejects every one after the handshake (libsoup's default), which is a
 * reset on the first request rather than an HTTP error. */
static gboolean on_server_accept_client_certificate(SoupServerMessage *msg,
                                                    GTlsCertificate *cert,
                                                    GTlsCertificateFlags errors,
                                                    gpointer data)
{
    (void)msg;
    (void)cert;
    (void)data;
    return errors == 0;
}

static void on_server_request_started(SoupServer *server, SoupServerMessage *msg,
                                      gpointer data)
{
    HttpServerData *s = data;

    g_signal_connect_object(msg, "got-headers", G_CALLBACK(on_server_headers),
                            server, 0);
    if (s->tls_client_ca)
        g_signal_connect(msg, "accept-certificate",
                         G_CALLBACK(on_server_accept_client_certificate), NULL);
}

/* The one upgrade this server can finish. `Upgrade` is a token list, so the
 * comparison is by token and case-insensitive: `websocket2` is not WebSocket,
 * and `h2c` is an ordinary request the handler answers. */
static bool http_is_websocket_upgrade(SoupServerMessage *msg)
{
    return soup_message_headers_header_contains(
        soup_server_message_get_request_headers(msg), "Upgrade", "websocket");
}

static void on_server_request(SoupServer *server, SoupServerMessage *msg,
                              const char *path, GHashTable *query, gpointer data)
{
    HttpServerData *s = data;

    (void)path;
    /* The gate runs before anything is built: a refused remote never reaches
     * the handler, and answering it is soup's shape, not the handler's. */
    if (!http_server_admits(s, msg))
        return;

    /*
     * **A body past `MaxBody` never reaches the handler.** `on_server_headers`
     * above answered a declared length past it with nothing read, and marked
     * a chunked one that went past it while arriving (and stopped keeping it).
     * The size is asked again here for a limit lowered in between. The answer
     * is the `413` a client understands, with the limit in it.
     */
    if (soup_server_message_get_status(msg) == SOUP_STATUS_REQUEST_ENTITY_TOO_LARGE)
        return;
    if (s->max_body > 0 && g_object_get_data(G_OBJECT(msg), HTTP_BODY_OVER)) {
        http_server_too_large(s, msg);
        return;
    }

    SoupMessageBody *rbody = soup_server_message_get_request_body(msg);
    GBytes          *flat  = rbody ? soup_message_body_flatten(rbody) : NULL;

    if (s->max_body > 0 && flat && g_bytes_get_size(flat) > (gsize)s->max_body) {
        g_clear_pointer(&flat, g_bytes_unref);
        http_server_too_large(s, msg);
        return;
    }

    GUri           *uri = soup_server_message_get_uri(msg);
    const char     *upath = uri ? g_uri_get_path(uri) : NULL;
    JSValue         proto = JS_GetClassProto(s->ctx, http_request_class_id);
    JSValue         req = JS_NewObjectProtoClass(s->ctx, proto, http_request_class_id);
    HttpReqData    *r;

    JS_FreeValue(s->ctx, proto);
    if (JS_IsException(req)) {
        g_clear_pointer(&flat, g_bytes_unref);
        return;
    }
    r = g_new0(HttpReqData, 1);
    r->msg = g_object_ref(msg);
    r->server = g_object_ref(server);
    JS_SetOpaque(req, r);

    JS_SetPropertyStr(s->ctx, req, "Method",
                      JS_NewString(s->ctx, soup_server_message_get_method(msg)));
    JS_SetPropertyStr(s->ctx, req, "Path",
                      JS_NewString(s->ctx, upath && upath[0] ? upath : "/"));
    JSValue q = JS_NewObject(s->ctx);
    if (query) {
        HttpServerHeadersWalk w = { s->ctx, q };

        g_hash_table_foreach(query, http_server_query_foreach, &w);
    }
    JS_SetPropertyStr(s->ctx, req, "Query", q);

    JSValue hobj = JS_NewObject(s->ctx);
    HttpServerHeadersWalk w = { s->ctx, hobj };

    soup_message_headers_foreach(soup_server_message_get_request_headers(msg),
                                 http_server_header_foreach, &w);
    JS_SetPropertyStr(s->ctx, req, "Headers", hobj);

    gsize       flen  = flat ? g_bytes_get_size(flat) : 0;
    const void *fdata = flat ? g_bytes_get_data(flat, NULL) : NULL;

    JS_SetPropertyStr(s->ctx, req, "Body", bta_bytes_new(s->ctx, fdata, flen ? flen : 0));
    g_clear_pointer(&flat, g_bytes_unref);

    const char *remote = soup_server_message_get_remote_host(msg);

    JS_SetPropertyStr(s->ctx, req, "Remote", JS_NewString(s->ctx, remote ? remote : ""));

    /*
     * **The handler is held for the length of its own call.** The reference is
     * documented as replaceable while running, and a handler that installs its
     * successor (`srv.Request = next`) freed the closure it was executing in:
     * `http_server_set_request` drops the old value at once, and the next
     * allocation inside the running function was a heap-use-after-free --
     * ASan's report on the first request. **The server outlives the call**: it
     * holds itself while it listens, and a `Stop` in here waits for
     * `in_handler` to come down.
     */
    JSContext *ctx = s->ctx;

    bool threw = false;

    s->in_handler++;
    if (JS_IsFunction(ctx, s->handler)) {
        JSValue fn  = JS_DupValue(ctx, s->handler);

        r->dispatching = true;
        JSValue ret = JS_Call(ctx, fn, JS_UNDEFINED, 1, &req);
        r->dispatching = false;

        if (JS_IsException(ret)) {
            threw = true;
            bta_dump_error(ctx);
        }
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, fn);
        bta_drain_jobs(JS_GetRuntime(ctx));
    }
    s->in_handler--;

    /*
     * **Held and not answered yet: paused, and the request lives on** -- in the
     * wrapper the handler kept, with our reference to the message, the
     * deadline and the client's leaving each able to end it. A handler that
     * threw is not trusted to answer later: it gets its 500 now.
     */
    if (r->held && !r->answered && !threw && r->msg) {
        soup_server_message_pause(msg);
        r->gone_id = g_signal_connect(msg, "disconnected", G_CALLBACK(http_req_gone), r);
        if (r->hold_ms > 0)
            r->deadline = g_timeout_add((guint)r->hold_ms, http_req_deadline, r);
        JS_FreeValue(ctx, req);
        return;
    }

    /*
     * **An upgrade the handler leaves unanswered belongs to the WebSocket
     * handler.** soup runs normal handlers before it tries the upgrade, so a
     * `500` here would make `WebSocket` unreachable; answering (401, 404, a
     * page) still wins. Only `Upgrade: websocket` is offered: `h2c` or a
     * custom protocol is an ordinary request this server cannot switch, and
     * an unanswered one is still the `500` below. **Nor is an upgrade handed
     * to a server finalised during the call**: soup would call the WebSocket
     * handler with that server's freed struct -- the `500` refuses it.
     */
    if (s && !r->answered && !threw && !r->held &&
        JS_IsFunction(ctx, s->ws_handler) && http_is_websocket_upgrade(msg)) {
        http_req_release(r);
        JS_FreeValue(ctx, req);
        return;
    }

    /* A handler that returns without answering gets a 500: hanging the
     * connection instead would fail silently and forever. */
    if (!r->answered)
        soup_server_message_set_status(msg, 500, NULL);
    /* The message outlives nothing here: a later Answer throws instead of
     * writing into freed memory. */
    r->held = false;
    http_req_release(r);
    JS_FreeValue(ctx, req);
}

static JSValue http_server_get_running(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "Running: not an Http server");
    return JS_NewBool(ctx, s->running);
}

static JSValue http_server_get_port(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "Port: not an Http server");
    return JS_NewInt32(ctx, s->port);
}

static JSValue http_server_set_port(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);
    int32_t         n = 0;

    if (!s)
        return JS_ThrowTypeError(ctx, "Port: not an Http server");
    if (!bta_to_int(ctx, v, "Port", &n))
        return JS_EXCEPTION;
    if (n < 0 || n > 65535)
        return JS_ThrowRangeError(ctx, "Port: %d is not a port", n);
    s->port = n;
    return JS_UNDEFINED;
}

static JSValue http_server_get_url(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "Url: not an Http server");
    return JS_NewString(ctx, s->url ? s->url : "");
}

static JSValue http_server_get_maxbody(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "MaxBody: not an Http server");
    return JS_NewInt32(ctx, s->max_body);
}

static JSValue http_server_set_maxbody(JSContext *ctx, JSValueConst this_val,
                                       JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);
    int32_t         n = 0;

    if (!s)
        return JS_ThrowTypeError(ctx, "MaxBody: not an Http server");
    if (!bta_to_int(ctx, v, "MaxBody", &n))
        return JS_EXCEPTION;
    if (n < 0)
        return JS_ThrowRangeError(ctx, "MaxBody: %d is negative", n);
    s->max_body = n;
    return JS_UNDEFINED;
}

static JSValue http_server_get_host(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "Host: not an Http server");
    return JS_NewString(ctx, s->local ? "local" : "any");
}

static JSValue http_server_set_host(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);
    const char     *h;

    if (!s)
        return JS_ThrowTypeError(ctx, "Host: not an Http server");
    h = JS_ToCString(ctx, v);
    if (!h)
        return JS_EXCEPTION;
    if (!strcmp(h, "local")) {
        s->local = true;
    } else if (!strcmp(h, "any")) {
        s->local = false;
    } else {
        JS_FreeCString(ctx, h);
        return JS_ThrowTypeError(ctx, "Host must be \"local\" or \"any\"");
    }
    JS_FreeCString(ctx, h);
    return JS_UNDEFINED;
}

static JSValue http_server_get_path(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "SocketPath: not an Http server");
    return JS_NewString(ctx, s->unix_path ? s->unix_path : "");
}

static JSValue http_server_set_path(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);
    const char     *p;

    if (!s)
        return JS_ThrowTypeError(ctx, "SocketPath: not an Http server");
    if (s->running)
        return JS_ThrowTypeError(ctx, "SocketPath: set before Start");
    if (JS_IsNull(v) || JS_IsUndefined(v)) {
        g_free(s->unix_path);
        s->unix_path = NULL;
        return JS_UNDEFINED;
    }
    p = JS_ToCString(ctx, v);
    if (!p)
        return JS_EXCEPTION;
    g_free(s->unix_path);
    s->unix_path = p[0] ? g_strdup(p) : NULL;
    JS_FreeCString(ctx, p);
    return JS_UNDEFINED;
}

static JSValue http_server_get_name(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "ServerName: not an Http server");
    return JS_NewString(ctx, s->server_name ? s->server_name : "");
}

static JSValue http_server_set_name(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);
    const char     *n;

    if (!s)
        return JS_ThrowTypeError(ctx, "ServerName: not an Http server");
    if (JS_IsNull(v) || JS_IsUndefined(v)) {
        g_free(s->server_name);
        s->server_name = NULL;
        return JS_UNDEFINED;
    }
    n = http_header_cstring(ctx, v, "Http.Server", "ServerName");
    if (!n)
        return JS_EXCEPTION;
    g_free(s->server_name);
    s->server_name = g_strdup(n);
    JS_FreeCString(ctx, n);
    return JS_UNDEFINED;
}

/* Tls is { Cert, Key, ClientCA, RequireClientCert } files, or nothing: dups
 * on success. `ClientCA` enables client certificates (requested unless
 * `RequireClientCert` says required, which needs a CA to validate them). */
static bool http_server_parse_tls(JSContext *ctx, JSValueConst v, const char *who,
                                  char **cert, char **key,
                                  char **client_ca, bool *require_client)
{
    JSValue     cv;
    JSValue     kv;
    JSValue     cav;
    JSValue     rqv;
    const char *cs = NULL;
    const char *ks = NULL;
    const char *cas = NULL;
    bool        need = false;

    *cert = NULL;
    *key = NULL;
    *client_ca = NULL;
    *require_client = false;
    if (JS_IsUndefined(v) || JS_IsNull(v))
        return true;
    if (!JS_IsObject(v) || JS_IsArray(v) || JS_IsFunction(ctx, v)) {
        JS_ThrowTypeError(ctx, "%s: Tls must be an object with Cert and Key", who);
        return false;
    }
    cv  = JS_GetPropertyStr(ctx, v, "Cert");
    kv  = JS_GetPropertyStr(ctx, v, "Key");
    cav = JS_GetPropertyStr(ctx, v, "ClientCA");
    rqv = JS_GetPropertyStr(ctx, v, "RequireClientCert");
    cs  = (JS_IsUndefined(cv)  || JS_IsNull(cv))  ? NULL : JS_ToCString(ctx, cv);
    ks  = (JS_IsUndefined(kv)  || JS_IsNull(kv))  ? NULL : JS_ToCString(ctx, kv);
    cas = (JS_IsUndefined(cav) || JS_IsNull(cav)) ? NULL : JS_ToCString(ctx, cav);
    if ((!JS_IsUndefined(cv) && !JS_IsNull(cv) && !cs) ||
        (!JS_IsUndefined(kv) && !JS_IsNull(kv) && !ks) ||
        (!JS_IsUndefined(cav) && !JS_IsNull(cav) && !cas)) {
        JS_FreeValue(ctx, cv);
        JS_FreeValue(ctx, kv);
        JS_FreeValue(ctx, cav);
        JS_FreeValue(ctx, rqv);
        if (cs)  JS_FreeCString(ctx, cs);
        if (ks)  JS_FreeCString(ctx, ks);
        if (cas) JS_FreeCString(ctx, cas);
        return false;
    }
    if (!cs || !ks) {
        JS_ThrowTypeError(ctx, "%s: Tls needs a Cert and a Key", who);
        if (cs)
            JS_FreeCString(ctx, cs);
        if (ks)
            JS_FreeCString(ctx, ks);
        if (cas)
            JS_FreeCString(ctx, cas);
        JS_FreeValue(ctx, cv);
        JS_FreeValue(ctx, kv);
        JS_FreeValue(ctx, cav);
        JS_FreeValue(ctx, rqv);
        return false;
    }
    if (!JS_IsUndefined(rqv) && !JS_IsNull(rqv))
        need = JS_ToBool(ctx, rqv) > 0;
    if (need && !cas) {
        JS_ThrowTypeError(ctx, "%s: RequireClientCert needs a ClientCA", who);
        JS_FreeCString(ctx, cs);
        JS_FreeCString(ctx, ks);
        JS_FreeValue(ctx, cv);
        JS_FreeValue(ctx, kv);
        JS_FreeValue(ctx, cav);
        JS_FreeValue(ctx, rqv);
        return false;
    }
    *cert = g_strdup(cs);
    *key = g_strdup(ks);
    *client_ca = cas ? g_strdup(cas) : NULL;
    *require_client = need;
    JS_FreeCString(ctx, cs);
    JS_FreeCString(ctx, ks);
    if (cas)
        JS_FreeCString(ctx, cas);
    JS_FreeValue(ctx, cv);
    JS_FreeValue(ctx, kv);
    JS_FreeValue(ctx, cav);
    JS_FreeValue(ctx, rqv);
    if (!*cert || !*key || (cas && !*client_ca)) {
        g_free(*cert);
        g_free(*key);
        g_free(*client_ca);
        *cert = *key = *client_ca = NULL;
        JS_ThrowPlainError(ctx, "%s: out of memory", who);
        return false;
    }
    return true;
}

/* Allow is a list of exact IPs or CIDR blocks, or nothing (open). */
static bool http_server_parse_allow(JSContext *ctx, JSValueConst v, const char *who,
                                    char ***out, GPtrArray **masks_out)
{
    uint32_t n = 0;
    char   **list;
    GPtrArray *masks;

    *out = NULL;
    *masks_out = NULL;
    if (JS_IsUndefined(v) || JS_IsNull(v))
        return true;
    if (!JS_IsArray(v)) {
        JS_ThrowTypeError(ctx, "%s: Allow must be a list of addresses", who);
        return false;
    }
    JSValue lenv = JS_GetPropertyStr(ctx, v, "length");

    if (JS_ToUint32(ctx, &n, lenv)) {
        JS_FreeValue(ctx, lenv);
        return false;
    }
    JS_FreeValue(ctx, lenv);
    list = g_new0(char *, n + 1);
    masks = g_ptr_array_new_with_free_func(g_object_unref);
    for (uint32_t i = 0; i < n; i++) {
        JSValue     e = JS_GetPropertyUint32(ctx, v, i);
        const char *s = JS_ToCString(ctx, e);

        JS_FreeValue(ctx, e);
        if (!s) {
            g_ptr_array_unref(masks);
            g_strfreev(list);
            return false;
        }
        list[i] = g_strdup(s);
        if (strchr(s, '/')) {
            GInetAddressMask *mask = g_inet_address_mask_new_from_string(s, NULL);

            if (!mask) {
                JS_ThrowTypeError(ctx, "%s: '%s' is not an address or CIDR", who, s);
                JS_FreeCString(ctx, s);
                g_ptr_array_unref(masks);
                g_strfreev(list);
                return false;
            }
            g_ptr_array_add(masks, mask);
        }
        JS_FreeCString(ctx, s);
        if (!list[i]) {
            g_ptr_array_unref(masks);
            g_strfreev(list);
            return false;
        }
    }
    if (masks->len == 0) {
        g_ptr_array_unref(masks);
        masks = NULL;
    }
    *out = list;
    *masks_out = masks;
    return true;
}

/* Auth is { Realm, Users } or nothing: realm plus a user->pass table. */
static bool http_server_parse_auth(JSContext *ctx, JSValueConst v, const char *who,
                                   char **realm, GHashTable **users)
{
    JSValue     rv;
    JSValue     uv;
    const char *rs;

    *realm = NULL;
    *users = NULL;
    if (JS_IsUndefined(v) || JS_IsNull(v))
        return true;
    if (!JS_IsObject(v) || JS_IsArray(v) || JS_IsFunction(ctx, v)) {
        JS_ThrowTypeError(ctx, "%s: Auth must be an object with Realm and Users", who);
        return false;
    }
    rv = JS_GetPropertyStr(ctx, v, "Realm");
    uv = JS_GetPropertyStr(ctx, v, "Users");
    if (JS_IsUndefined(rv) || JS_IsNull(rv) ||
        !JS_IsObject(uv) || JS_IsArray(uv) || JS_IsFunction(ctx, uv)) {
        JS_ThrowTypeError(ctx, "%s: Auth needs a Realm and Users", who);
        JS_FreeValue(ctx, rv);
        JS_FreeValue(ctx, uv);
        return false;
    }
    rs = http_header_cstring(ctx, rv, who, "the Realm");
    JS_FreeValue(ctx, rv);
    if (!rs) {
        JS_FreeValue(ctx, uv);
        return false;
    }
    *realm = g_strdup(rs);
    JS_FreeCString(ctx, rs);
    if (!*realm) {
        JS_FreeValue(ctx, uv);
        return false;
    }
    *users = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    JSPropertyEnum *tab = NULL;
    uint32_t        len = 0;

    if (JS_GetOwnPropertyNames(ctx, &tab, &len, (JSValue)uv,
                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
        for (uint32_t i = 0; i < len; i++) {
            const char *k = JS_AtomToCString(ctx, tab[i].atom);
            JSValue     vv = JS_GetProperty(ctx, uv, tab[i].atom);
            const char *vs = JS_ToCString(ctx, vv);

            if (k && vs)
                g_hash_table_insert(*users, g_strdup(k), g_strdup(vs));
            if (k)
                JS_FreeCString(ctx, k);
            if (vs)
                JS_FreeCString(ctx, vs);
            JS_FreeValue(ctx, vv);
        }
        JS_FreePropertyEnum(ctx, tab, len);
    }
    JS_FreeValue(ctx, uv);
    return true;
}

static JSValue http_server_get_tls(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);
    JSValue         o;

    if (!s)
        return JS_ThrowTypeError(ctx, "Tls: not an Http server");
    if (!s->tls_cert)
        return JS_NULL;
    o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "Cert", JS_NewString(ctx, s->tls_cert));
    JS_SetPropertyStr(ctx, o, "Key", JS_NewString(ctx, s->tls_key ? s->tls_key : ""));
    JS_SetPropertyStr(ctx, o, "ClientCA",
                      JS_NewString(ctx, s->tls_client_ca ? s->tls_client_ca : ""));
    JS_SetPropertyStr(ctx, o, "RequireClientCert", JS_NewBool(ctx, s->tls_require_client));
    return o;
}

static JSValue http_server_set_tls(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);
    char           *cert = NULL;
    char           *key = NULL;
    char           *client_ca = NULL;
    bool            require_client = false;

    if (!s)
        return JS_ThrowTypeError(ctx, "Tls: not an Http server");
    if (!http_server_parse_tls(ctx, v, "Tls", &cert, &key,
                               &client_ca, &require_client))
        return JS_EXCEPTION;
    g_free(s->tls_cert);
    g_free(s->tls_key);
    g_free(s->tls_client_ca);
    s->tls_cert = cert;
    s->tls_key = key;
    s->tls_client_ca = client_ca;
    s->tls_require_client = require_client;
    return JS_UNDEFINED;
}

static JSValue http_server_get_allow(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);
    JSValue         out;

    if (!s)
        return JS_ThrowTypeError(ctx, "Allow: not an Http server");
    out = JS_NewArray(ctx);
    if (s->allow) {
        uint32_t i = 0;

        for (char **a = s->allow; *a; a++, i++)
            JS_SetPropertyUint32(ctx, out, i, JS_NewString(ctx, *a));
    }
    return out;
}

static JSValue http_server_set_allow(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);
    char         **allow = NULL;
    GPtrArray     *masks = NULL;

    if (!s)
        return JS_ThrowTypeError(ctx, "Allow: not an Http server");
    if (!http_server_parse_allow(ctx, v, "Allow", &allow, &masks))
        return JS_EXCEPTION;
    if (s->allow)
        g_strfreev(s->allow);
    if (s->allow_masks)
        g_ptr_array_unref(s->allow_masks);
    s->allow = allow;
    s->allow_masks = masks;
    return JS_UNDEFINED;
}

/* WebSocketProtocols is a list of names, or nothing. */
static bool http_server_parse_protocols(JSContext *ctx, JSValueConst v, const char *who,
                                        char ***out)
{
    uint32_t n = 0;
    char   **list;

    *out = NULL;
    if (JS_IsUndefined(v) || JS_IsNull(v))
        return true;
    if (!JS_IsArray(v)) {
        JS_ThrowTypeError(ctx, "%s: WebSocketProtocols must be a list", who);
        return false;
    }
    JSValue lenv = JS_GetPropertyStr(ctx, v, "length");

    if (JS_ToUint32(ctx, &n, lenv)) {
        JS_FreeValue(ctx, lenv);
        return false;
    }
    JS_FreeValue(ctx, lenv);
    if (n == 0)
        return true;
    list = g_new0(char *, n + 1);
    for (uint32_t i = 0; i < n; i++) {
        JSValue     e = JS_GetPropertyUint32(ctx, v, i);
        const char *s;

        if (JS_IsException(e)) {
            g_strfreev(list);
            return false;
        }
        if (!JS_IsString(e)) {
            JS_FreeValue(ctx, e);
            g_strfreev(list);
            JS_ThrowTypeError(ctx, "%s: every protocol is text", who);
            return false;
        }
        s = JS_ToCString(ctx, e);
        JS_FreeValue(ctx, e);
        if (!s) {
            g_strfreev(list);
            return false;
        }
        list[i] = g_strdup(s);
        JS_FreeCString(ctx, s);
        if (!list[i]) {
            g_strfreev(list);
            return false;
        }
    }
    *out = list;
    return true;
}

static JSValue http_server_get_ws_protocols(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);
    JSValue         out;

    if (!s)
        return JS_ThrowTypeError(ctx, "WebSocketProtocols: not an Http server");
    out = JS_NewArray(ctx);
    if (s->ws_protocols) {
        for (uint32_t i = 0; s->ws_protocols[i]; i++)
            JS_SetPropertyUint32(ctx, out, i, JS_NewString(ctx, s->ws_protocols[i]));
    }
    return out;
}

static JSValue http_server_set_ws_protocols(JSContext *ctx, JSValueConst this_val,
                                            JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);
    char         **list = NULL;

    if (!s)
        return JS_ThrowTypeError(ctx, "WebSocketProtocols: not an Http server");
    if (s->running)
        return JS_ThrowTypeError(ctx, "WebSocketProtocols: set before Start");
    if (!http_server_parse_protocols(ctx, v, "WebSocketProtocols", &list))
        return JS_EXCEPTION;
    g_strfreev(s->ws_protocols);
    s->ws_protocols = list;
    return JS_UNDEFINED;
}

static JSValue http_server_get_ws_origin(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "WebSocketOrigin: not an Http server");
    return JS_NewString(ctx, s->ws_origin ? s->ws_origin : "");
}

static JSValue http_server_set_ws_origin(JSContext *ctx, JSValueConst this_val,
                                         JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);
    const char     *o;

    if (!s)
        return JS_ThrowTypeError(ctx, "WebSocketOrigin: not an Http server");
    if (s->running)
        return JS_ThrowTypeError(ctx, "WebSocketOrigin: set before Start");
    if (JS_IsNull(v) || JS_IsUndefined(v)) {
        g_free(s->ws_origin);
        s->ws_origin = NULL;
        return JS_UNDEFINED;
    }
    o = JS_ToCString(ctx, v);
    if (!o)
        return JS_EXCEPTION;
    g_free(s->ws_origin);
    s->ws_origin = o[0] ? g_strdup(o) : NULL;
    JS_FreeCString(ctx, o);
    return JS_UNDEFINED;
}

static JSValue http_server_get_ws_keepalive(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "WebSocketKeepalive: not an Http server");
    return JS_NewInt32(ctx, (int32_t)s->ws_keepalive);
}

static JSValue http_server_set_ws_keepalive(JSContext *ctx, JSValueConst this_val,
                                            JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);
    int32_t         n = 0;

    if (!s)
        return JS_ThrowTypeError(ctx, "WebSocketKeepalive: not an Http server");
    if (!bta_to_int(ctx, v, "WebSocketKeepalive", &n))
        return JS_EXCEPTION;
    if (n < 0)
        return JS_ThrowRangeError(ctx, "WebSocketKeepalive: %d is negative", n);
    s->ws_keepalive = (guint)n;
    return JS_UNDEFINED;
}

static JSValue http_server_get_auth(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);
    JSValue         o;
    JSValue         users;

    if (!s)
        return JS_ThrowTypeError(ctx, "Auth: not an Http server");
    /* An open server reads back as nothing, like a client with no
     * credentials -- a realm named "" is not what "open" means. */
    if (!s->auth_realm)
        return JS_NULL;
    o = JS_NewObject(ctx);
    users = JS_NewObject(ctx);
    if (s->auth_users) {
        GHashTableIter it;
        gpointer       k;
        gpointer       val;

        g_hash_table_iter_init(&it, s->auth_users);
        while (g_hash_table_iter_next(&it, &k, &val))
            JS_SetPropertyStr(ctx, users, (const char *)k,
                              JS_NewString(ctx, (const char *)val));
    }
    JS_SetPropertyStr(ctx, o, "Realm", JS_NewString(ctx, s->auth_realm));
    JS_SetPropertyStr(ctx, o, "Users", users);
    return o;
}

static JSValue http_server_set_auth(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);
    char           *realm = NULL;
    GHashTable     *users = NULL;

    if (!s)
        return JS_ThrowTypeError(ctx, "Auth: not an Http server");
    if (!http_server_parse_auth(ctx, v, "Auth", &realm, &users))
        return JS_EXCEPTION;
    g_free(s->auth_realm);
    if (s->auth_users)
        g_hash_table_unref(s->auth_users);
    s->auth_realm = realm;
    s->auth_users = users;
    /* Live when running (a gate answers for what the object holds now),
     * built at Start otherwise. */
    http_server_apply_auth(s);
    return JS_UNDEFINED;
}

static JSValue http_server_get_request(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "Request: not an Http server");
    if (JS_IsUndefined(s->handler))
        return JS_UNDEFINED;
    return JS_DupValue(ctx, s->handler);
}

static JSValue http_server_set_request(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "Request: not an Http server");
    if (JS_IsNull(v) || JS_IsUndefined(v)) {
        JS_FreeValue(ctx, s->handler);
        s->handler = JS_UNDEFINED;
        return JS_UNDEFINED;
    }
    if (!JS_IsFunction(ctx, v))
        return JS_ThrowTypeError(ctx, "Request must be a function");
    JS_FreeValue(ctx, s->handler);
    s->handler = JS_DupValue(ctx, v);
    return JS_UNDEFINED;
}


static JSValue http_server_start(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    HttpServerData *s = http_server_data(this_val);
    GError         *err = NULL;
    bool            ok;

    if (!s)
        return JS_ThrowTypeError(ctx, "Start: not an Http server");
    if (s->running)
        return JS_ThrowTypeError(ctx, "Http.Server.Start: already running");
    if (!JS_IsFunction(ctx, s->handler) && !JS_IsFunction(ctx, s->ws_handler))
        return JS_ThrowTypeError(ctx,
            "Http.Server.Start: Request or WebSocket is required: a server with "
            "nothing to answer with");
    if (s->server_name && s->server_name[0])
        s->server = soup_server_new("server-header", s->server_name, NULL);
    else
        s->server = soup_server_new(NULL, NULL);
    if (!s->server)
        return JS_ThrowPlainError(ctx, "Http.Server.Start: cannot make a server");
    if (s->tls_cert) {
        GTlsCertificate *cert =
            g_tls_certificate_new_from_files(s->tls_cert, s->tls_key, &err);

        if (!cert) {
            char *detail = g_strdup_printf("Http.Server.Start: cannot read a certificate: %s",
                                           bta_gerror_text(err));

            g_clear_error(&err);
            g_object_unref(s->server);
            s->server = NULL;
            JSValue e = JS_ThrowPlainError(ctx, "%s", detail);

            g_free(detail);
            return e;
        }
        soup_server_set_tls_certificate(s->server, cert);
        g_object_unref(cert);
    }
    if (s->tls_client_ca) {
        GTlsDatabase *db = g_tls_file_database_new(s->tls_client_ca, &err);

        if (!db) {
            /* bta_throw_text: a path outgrows the 256 bytes JS_Throw* keeps. */
            JSValue e = bta_throw_text(ctx, "Http.Server.Start: cannot read the "
                                            "client CA '%s': %s",
                                       s->tls_client_ca, bta_gerror_text(err));

            g_clear_error(&err);
            g_object_unref(s->server);
            s->server = NULL;
            return e;
        }
        soup_server_set_tls_database(s->server, db);
        g_clear_object(&s->tls_db);
        s->tls_db = db;
    } else {
        g_clear_object(&s->tls_db);
    }
    if (s->tls_require_client)
        soup_server_set_tls_auth_mode(s->server, G_TLS_AUTHENTICATION_REQUIRED);
    else if (s->tls_client_ca)
        soup_server_set_tls_auth_mode(s->server, G_TLS_AUTHENTICATION_REQUESTED);
    g_object_set_data(G_OBJECT(s->server), HTTP_SERVER_OWNER, s);
    g_signal_connect(s->server, "request-started",
                     G_CALLBACK(on_server_request_started), s);
    SoupServerListenOptions flags = s->tls_cert ? SOUP_SERVER_LISTEN_HTTPS : 0;

    if (s->unix_path) {
#ifdef G_OS_WIN32
        g_object_unref(s->server);
        s->server = NULL;
        return JS_ThrowPlainError(ctx, "Http.Server.Start: a Unix socket is not "
                                       "available on Windows");
#else
        if (strlen(s->unix_path) > bta_unix_path_max()) {
            JSValue e = bta_throw_text(ctx, "Http.Server.Start: '%s' is longer than "
                                            "the %u bytes a Unix socket can name",
                                       s->unix_path, (unsigned)bta_unix_path_max());

            g_object_unref(s->server);
            s->server = NULL;
            return e;
        }

        const char *stale_why = bta_unix_clear_stale(s->unix_path);

        if (stale_why) {
            JSValue e = bta_throw_text(ctx, "Http.Server.Start: cannot listen on "
                                            "'%s': %s", s->unix_path, stale_why);

            g_object_unref(s->server);
            s->server = NULL;
            return e;
        }

        GSocket *sock = g_socket_new(G_SOCKET_FAMILY_UNIX, G_SOCKET_TYPE_STREAM,
                                     G_SOCKET_PROTOCOL_DEFAULT, &err);
        GSocketAddress *addr = sock ? g_unix_socket_address_new(s->unix_path) : NULL;
        bool bound = false;

        ok = sock && addr;
        if (ok && !g_socket_bind(sock, addr, TRUE, &err))
            ok = false;
        else if (ok) {
            bound = true;
            if (!g_socket_listen(sock, &err))
                ok = false;
            else if (!soup_server_listen_socket(s->server, sock, flags, &err))
                ok = false;
        }
        if (addr)
            g_object_unref(addr);
        if (sock)
            g_object_unref(sock);
        if (!ok) {
            if (bound)
                g_unlink(s->unix_path);
            JSValue e = bta_throw_text(ctx, "Http.Server.Start: cannot listen on "
                                            "'%s': %s",
                                       s->unix_path, bta_gerror_text(err));

            g_clear_error(&err);
            g_object_unref(s->server);
            s->server = NULL;
            return e;
        }
        s->unix_bound = true;
        g_free(s->url);
        s->url = g_strdup_printf("unix:%s", s->unix_path);
#endif
    } else {
        if (s->local)
            ok = soup_server_listen_local(s->server, (guint)s->port, flags, &err);
        else
            ok = soup_server_listen_all(s->server, (guint)s->port, flags, &err);
        if (!ok) {
            char *detail = g_strdup_printf("Http.Server.Start: cannot listen on %d: %s",
                                           s->port, bta_gerror_text(err));

            g_clear_error(&err);
            g_object_unref(s->server);
            s->server = NULL;
            JSValue e = JS_ThrowPlainError(ctx, "%s", detail);

            g_free(detail);
            return e;
        }
    }
    if (JS_IsFunction(ctx, s->handler)) {
        soup_server_add_handler(s->server, "/", on_server_request, s, NULL);
    }
    if (JS_IsFunction(ctx, s->ws_handler))
        soup_server_add_websocket_handler(s->server, "/", s->ws_origin, s->ws_protocols,
                                          on_server_websocket, s, NULL);
    s->running = true;
    /* It listens whatever the program still holds: a server kept by a `const`
     * of `Main` went with the return, before the first request. */
    s->keep = JS_DupValue(ctx, this_val);
    http_server_apply_auth(s);

    if (!s->unix_path) {
        GSList *uris = soup_server_get_uris(s->server);

        if (uris && uris->data) {
            GUri *uri = uris->data;

            if (g_uri_get_port(uri) > 0)
                s->port = g_uri_get_port(uri);
            g_free(s->url);
            s->url = g_uri_to_string(uri);
        }
        if (uris)
            g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
    }
    return JS_UNDEFINED;
}

/* The disconnect itself, once nothing is dispatching. **`s` may be gone
 * after it**: the reference it held on itself is the last thing it drops. */
static void http_server_finish_stop(HttpServerData *s)
{
    JSValue keep = s->keep;

    s->keep     = JS_UNDEFINED;
    s->running  = false;
    s->stopping = false;
    websocket_server_close_all(s);
    http_server_apply_auth(s);
    if (s->server) {
        http_server_disown(s);
        soup_server_disconnect(s->server);
        g_object_unref(s->server);
        s->server = NULL;
    }
    if (s->unix_bound && s->unix_path) {
        g_unlink(s->unix_path);
        s->unix_bound = false;
    }
    /* Empty again, as before the first Start: a URL nothing is listening on
     * is the answer to a question nobody asked. */
    g_free(s->url);
    s->url = NULL;
    JS_FreeValue(s->ctx, keep);
}

static gboolean http_server_stop_idle(gpointer data)
{
    HttpServerData *s = data;

    s->stop_idle = 0;
    if (!s->stopping)
        return G_SOURCE_REMOVE;
    /* Its own handler still on the stack -- an idle runs inside a nested loop
     * as readily as outside one -- or its own late answer still being written:
     * wait, a little at a time. */
    if (s->in_handler > 0 || http_late_count(s->server) > 0) {
        s->stop_idle = g_timeout_add(10, http_server_stop_idle, s);
        return G_SOURCE_REMOVE;
    }
    http_server_finish_stop(s);
    return G_SOURCE_REMOVE;
}

static JSValue http_server_stop(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "Stop: not an Http server");
    if (!s->running)
        return JS_FALSE;

    /*
     * **A Stop from inside its own handler waits for the handler** -- its
     * own: another server's handler, or another server's answer still going
     * out, is no reason to keep this one's port. Disconnecting
     * now cut the response the handler had already written -- `Answer` only
     * fills the message in; soup sends it when the handler returns -- so the
     * client of a `/shutdown` endpoint saw a closed connection instead of the
     * answer. `Running` stays true until the idle runs, because the port is
     * still held: it is the truth about the socket and not a promise about the
     * call.
     */
    if (s->in_handler > 0 || http_late_count(s->server) > 0) {
        if (!s->stopping) {
            s->stopping  = true;
            s->stop_idle = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,
                                           http_server_stop_idle, s, NULL);
        }
        return JS_TRUE;
    }

    http_server_finish_stop(s);
    return JS_TRUE;
}

static JSValue http_server_get_websocket(JSContext *ctx, JSValueConst this_val)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "WebSocket: not an Http server");
    if (JS_IsUndefined(s->ws_handler))
        return JS_UNDEFINED;
    return JS_DupValue(ctx, s->ws_handler);
}

static JSValue http_server_set_websocket(JSContext *ctx, JSValueConst this_val, JSValueConst v)
{
    HttpServerData *s = http_server_data(this_val);

    if (!s)
        return JS_ThrowTypeError(ctx, "WebSocket: not an Http server");
    if (JS_IsNull(v) || JS_IsUndefined(v)) {
        JS_FreeValue(ctx, s->ws_handler);
        s->ws_handler = JS_UNDEFINED;
        return JS_UNDEFINED;
    }
    if (!JS_IsFunction(ctx, v))
        return JS_ThrowTypeError(ctx, "Http.Server.WebSocket must be a function");
    JS_FreeValue(ctx, s->ws_handler);
    s->ws_handler = JS_DupValue(ctx, v);
    return JS_UNDEFINED;
}

/* type HttpServer */
static const JSCFunctionListEntry http_server_props[] = {
    /* Request
     *   assign `(req) => …`. **Required before `Start` unless `WebSocket` is
     *   set**, and replaceable while running — even from inside the handler:
     *   the running one finishes its request and the next goes to the new one.
     *   **An `Upgrade: websocket` it leaves unanswered is offered to
     *   `WebSocket`**; any other request left unanswered is a `500`
     */
    JS_CGETSET_DEF("Request",    http_server_get_request, http_server_set_request),
    /* WebSocket
     *   assign `(socket) => …`: a `WebSocket` already open, for the upgrade
     *   path `/` (which matches every path). Set its `OnMessage`/`OnClosed`
     *   handlers here; **the handler itself is the open event**. `Request` is
     *   not required when this is set. **`Request` runs first**: answer (401,
     *   404…) to refuse, or return without answering to hand the upgrade here
     */
    JS_CGETSET_DEF("WebSocket",  http_server_get_websocket, http_server_set_websocket),
    /* WebSocketOrigin
     *   the only `Origin` a WebSocket handshake may come from; `""` (the
     *   default) accepts any. **Read at `Start`**; assigning it while running
     *   is refused
     */
    JS_CGETSET_DEF("WebSocketOrigin", http_server_get_ws_origin, http_server_set_ws_origin),
    /* WebSocketProtocols
     *   the subprotocols the server selects from; `[]` (the default) offers
     *   none. **Read at `Start`**; assigning it while running is refused
     */
    JS_CGETSET_DEF("WebSocketProtocols", http_server_get_ws_protocols,
                   http_server_set_ws_protocols),
    /* WebSocketKeepalive
     *   seconds between keepalive pings, `0` (the default) off. Applies to
     *   connections made after the assignment
     */
    JS_CGETSET_DEF("WebSocketKeepalive", http_server_get_ws_keepalive,
                   http_server_set_ws_keepalive),
    /* Port
     *   `8080` unless told; **`0` is ephemeral** — read it back after `Start`
     *   to learn which one it got, which is how a test or a one-off tool
     *   avoids fighting for a number
     */
    JS_CGETSET_DEF("Port",       http_server_get_port, http_server_set_port),
    /* Host
     *   `"local"` is loopback only and the default; **`"any"` is an explicit
     *   word**, because opening a port to the network should be something
     *   somebody typed
     */
    JS_CGETSET_DEF("Host",       http_server_get_host, http_server_set_host),
    /* SocketPath
     *   a Unix socket path, or `""`. A server with one listens there instead of
     *   `Host`/`Port`, and `Url` reads `unix:<path>`; `Stop` removes the file.
     *   **A socket a crash left behind is cleared at `Start`**; one another
     *   server listens on, a file that is not a socket, and a path past the
     *   107 bytes a socket can name are refused. An `Http.Client` with the
     *   same `SocketPath` talks to it. Unix only: `Start` refuses it on
     *   Windows. Set before `Start`
     */
    JS_CGETSET_DEF("SocketPath", http_server_get_path, http_server_set_path),
    /* ServerName
     *   the `Server:` header; `""` for soup's own
     */
    JS_CGETSET_DEF("ServerName", http_server_get_name, http_server_set_name),
    /* Tls
     *   `{ Cert, Key, ClientCA, RequireClientCert }` files, or nothing:
     *   `https` when set, `null` when not. **Missing files fail at `Start`,
     *   naming them**. `ClientCA` validates client certificates and asks for
     *   one; `RequireClientCert` makes it mandatory, and needs a `ClientCA`
     */
    JS_CGETSET_DEF("Tls",        http_server_get_tls, http_server_set_tls),
    /* Allow
     *   a list of **exact IPs or CIDR blocks**, or nothing (open). A refused
     *   remote gets `403` before the handler runs, and before `Auth` asks it
     *   for a password. Exact means exact: on a
     *   dual-stack `"any"` server, `::1` is not `127.0.0.1`; `127.0.0.0/8`
     *   matches any IPv4 loopback address
     */
    JS_CGETSET_DEF("Allow",      http_server_get_allow, http_server_set_allow),
    /* Auth
     *   `{ Realm, Users }`: Basic over the whole server, `401` with the realm
     *   until the right password. Nothing set is open, and it reads back
     *   `null`. Like `Allow`, it takes effect at once
     */
    JS_CGETSET_DEF("Auth",       http_server_get_auth, http_server_set_auth),
    /* MaxBody
     *   bytes of request body accepted. **1 MiB when nothing is said**, `0`
     *   for no limit; a declared `Content-Length` past it is answered `413`
     *   **with the body never read**, and a body that arrives without one
     *   (chunked) stops being kept once it passes the number and is refused
     *   the same way. The handler runs for neither. With `Auth`, a request
     *   without the password gets its `401` whatever its size, and its body
     *   is not kept. A `WebSocket` message is held to it too, as that
     *   socket's `MaxSize`
     */
    JS_CGETSET_DEF("MaxBody",    http_server_get_maxbody, http_server_set_maxbody),
    /* Running
     *   `Port` is declared until `Start`, actual after; `Url` is `""` until
     *   then, and empty again after `Stop`
     */
    JS_CGETSET_DEF("Running",    http_server_get_running, NULL),
    /* Url -> string
     *   `""` until `Start`, the real one after, and empty again after `Stop`
     */
    JS_CGETSET_DEF("Url",        http_server_get_url, NULL),
    /* Start()
     *   listens until `Stop`, whether or not the program keeps the object;
     *   throws naming the reason (a busy port says which one). A second
     *   `Start` is refused
     */
    JS_CFUNC_DEF("Start", 0, http_server_start),
    /* Stop() -> boolean
     *   `true` while something was listening, `false` after — like signalling
     *   a reaped child. **From inside its own handler it waits for the
     *   handler**: `Answer` fills the message in and soup sends it when the
     *   handler returns, so `req.Answer(200, "bye"); srv.Stop();` answers
     *   first and disconnects after; so does an answer it gave late that is
     *   still being written. `Running` stays true until the deferred
     *   disconnect runs. **Another server's traffic never delays it**: a
     *   `Stop` from inside another server's handler disconnects at once
     */
    JS_CFUNC_DEF("Stop",  0, http_server_stop),
};

static JSValue js_http_server(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    JSValueConst opts = JS_UNDEFINED;
    JSValue proto;
    JSValue obj;
    HttpServerData *s;

    /* A bare port reads as "no options given" and listens on 8080: the same
     * trap as the client's, and worth naming rather than guessing. */
    if (argc > 0 && !JS_IsUndefined(argv[0]) && !JS_IsNull(argv[0])) {
        if (!JS_IsObject(argv[0]) || JS_IsArray(argv[0]) || JS_IsFunction(ctx, argv[0]))
            return JS_ThrowTypeError(ctx,
                "Http.Server([options]): the options are an object -- "
                "a port goes in one, as { Port: 8080 }");
        opts = argv[0];
    }
    if (!bta_options_refuse_who(ctx, opts, "Http.Server"))
        return JS_EXCEPTION;
    proto = JS_GetClassProto(ctx, http_server_class_id);
    obj = JS_NewObjectProtoClass(ctx, proto, http_server_class_id);
    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj))
        return obj;
    s = g_new0(HttpServerData, 1);
    s->ctx = ctx;
    s->handler = JS_UNDEFINED;
    s->ws_handler = JS_UNDEFINED;
    s->keep = JS_UNDEFINED;
    s->port = 8080;
    s->local = true;
    s->max_body = HTTP_SERVER_MAX_BODY;
    JS_SetOpaque(obj, s);
    http_servers = g_list_prepend(http_servers, s);

    if (JS_IsObject(opts)) {
        JSValue pv = JS_GetPropertyStr(ctx, opts, "Port");

        if (!JS_IsUndefined(pv) && !JS_IsNull(pv)) {
            int32_t n = 0;

            if (!bta_to_int(ctx, pv, "Port", &n)) {
                JS_FreeValue(ctx, pv);
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
            if (n < 0 || n > 65535) {
                JS_FreeValue(ctx, pv);
                JS_FreeValue(ctx, obj);
                return JS_ThrowRangeError(ctx, "Http.Server: Port %d is not a port", n);
            }
            s->port = n;
        }
        JS_FreeValue(ctx, pv);

        JSValue hv = JS_GetPropertyStr(ctx, opts, "Host");

        if (!JS_IsUndefined(hv) && !JS_IsNull(hv)) {
            const char *h = JS_ToCString(ctx, hv);
            bool        ok = h && (!strcmp(h, "local") || !strcmp(h, "any"));

            if (ok)
                s->local = !strcmp(h, "local");
            if (h)
                JS_FreeCString(ctx, h);
            if (!ok) {
                JS_FreeValue(ctx, hv);
                JS_FreeValue(ctx, obj);
                return JS_ThrowTypeError(ctx, "Http.Server: Host must be \"local\" or \"any\"");
            }
        }
        JS_FreeValue(ctx, hv);

        if (!http_text_opt(ctx, opts, "ServerName", "Http.Server", &s->server_name)) {
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }

        if (!http_text_opt(ctx, opts, "SocketPath", NULL, &s->unix_path)) {
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }
        if (s->unix_path && !s->unix_path[0]) {
            g_free(s->unix_path);
            s->unix_path = NULL;
        }

        JSValue tv = JS_GetPropertyStr(ctx, opts, "Tls");

        if (!JS_IsUndefined(tv) && !JS_IsNull(tv)) {
            if (!http_server_parse_tls(ctx, tv, "Http.Server",
                                       &s->tls_cert, &s->tls_key,
                                       &s->tls_client_ca, &s->tls_require_client)) {
                JS_FreeValue(ctx, tv);
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
        }
        JS_FreeValue(ctx, tv);

        JSValue av = JS_GetPropertyStr(ctx, opts, "Allow");

        if (!JS_IsUndefined(av) && !JS_IsNull(av)) {
            if (!http_server_parse_allow(ctx, av, "Http.Server",
                                         &s->allow, &s->allow_masks)) {
                JS_FreeValue(ctx, av);
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
        }
        JS_FreeValue(ctx, av);

        JSValue au = JS_GetPropertyStr(ctx, opts, "Auth");

        if (!JS_IsUndefined(au) && !JS_IsNull(au)) {
            if (!http_server_parse_auth(ctx, au, "Http.Server",
                                        &s->auth_realm, &s->auth_users)) {
                JS_FreeValue(ctx, au);
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
        }
        JS_FreeValue(ctx, au);
    }
    return obj;
}

static const JSClassDef client_def = {
    "HttpClient",
    .finalizer = http_client_finalizer,
    .gc_mark   = http_client_gc_mark,
};

static const JSClassDef server_def = {
    "HttpServer",
    .finalizer = http_server_finalizer,
    .gc_mark   = http_server_gc_mark,
};

static const JSClassDef request_def = {
    "HttpServerRequest",
    .finalizer = http_req_finalizer,
};

void bta_http_init(JSContext *ctx, JSValue global)
{
    JS_NewClassID(JS_GetRuntime(ctx), &http_client_class_id);
    JS_NewClass(JS_GetRuntime(ctx), http_client_class_id, &client_def);

    JSValue proto = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, proto, http_client_props, G_N_ELEMENTS(http_client_props));
    JS_SetClassProto(ctx, http_client_class_id, proto);

    JS_NewClassID(JS_GetRuntime(ctx), &http_server_class_id);
    JS_NewClass(JS_GetRuntime(ctx), http_server_class_id, &server_def);

    JSValue sproto = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, sproto, http_server_props, G_N_ELEMENTS(http_server_props));
    JS_SetClassProto(ctx, http_server_class_id, sproto);

    JS_NewClassID(JS_GetRuntime(ctx), &http_request_class_id);
    JS_NewClass(JS_GetRuntime(ctx), http_request_class_id, &request_def);

    JSValue rproto = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, rproto, http_request_props, G_N_ELEMENTS(http_request_props));
    JS_SetClassProto(ctx, http_request_class_id, rproto);

    if (!http_default_session)
        http_default_session = http_system_session_new();
    if (!http_default_sync_session)
        http_default_sync_session = http_system_session_new();

    http_multipart_init(ctx, global);
    websocket_init(ctx, global);

    JSValue http = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, http, http_props, G_N_ELEMENTS(http_props));
    JS_SetPropertyStr(ctx, global, "Http", http);
}

guint bta_http_pending(void)
{
    guint n = g_list_length(http_jobs) + g_list_length(websocket_live);

    for (GList *l = http_servers; l; l = l->next) {
        if (((HttpServerData *)l->data)->running)
            n++;
    }
    return n;
}

void bta_http_cleanup(void)
{
    while (websocket_live) {
        WebSocketData *w = websocket_live->data;

        websocket_force_close(w);
    }
    while (websocket_jobs) {
        WebSocketJob *job = websocket_jobs->data;

        websocket_job_free(job);
    }
    while (http_jobs) {
        HttpJob *job = http_jobs->data;

        g_cancellable_cancel(job->cancellable);
        http_job_free(job);
    }
    /* A client needs nothing here: its defaults object is reported to the
     * collector and freed by the finalizer against the runtime, so the
     * ordinary teardown frees it. A listening server holds itself, and its
     * port is not to outlive the program: stopped here, whatever is still
     * being written. Letting go of one may finalise others, so the list is
     * read from the start each time. */
    for (GList *l = http_servers; l; ) {
        HttpServerData *s = l->data;

        if (s->running) {
            http_server_finish_stop(s);
            l = http_servers;
        } else {
            l = l->next;
        }
    }
    g_clear_object(&http_default_session);
    g_clear_object(&http_default_sync_session);
}

#else /* no libsoup at build time */

/* No tables here: tests/api/Check.js reads them out of the branch above, and
 * tables nothing registers would only warn. The surface it checks is the same
 * either way, since every verb below keeps its name. */
static JSValue http_missing(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    return JS_ThrowPlainError(ctx,
        "this runtime was built without libsoup, so there is no HTTP client. "
        "Install libsoup3's development package and build again -- CMake "
        "finds it with pkg-config and prints which it found");
}

/* Same refusal through `new`: a constructor is a different call shape, not a
 * different answer. */
static JSValue http_missing_construct(JSContext *ctx, JSValueConst new_target,
                                      int argc, JSValueConst *argv)
{
    return http_missing(ctx, JS_UNDEFINED, argc, argv);
}

/* Every name the built branch registers, so a project written against a
 * runtime with libsoup fails where it calls rather than where it looks --
 * `tests/api/Check.js` reads the real tables out of that branch. **It is a
 * second list all the same**, and it fell out of step: the `*Wait` verbs took
 * a `[cancellable]` on 2026-11-02 and this kept the old arity, so a build
 * without libsoup (CI's macOS job) published `DeleteWait` with two parameters
 * where api.json says three. `checkUnbuiltNames` holds it to `http_props`. */
static const struct { const char *name; int arity; } http_missing_names[] = {
    { "Client",      1 }, { "Server",      1 },
    { "Request",     5 }, { "Get",         4 }, { "Post",        5 },
    { "Put",         5 }, { "Patch",       5 }, { "Delete",      4 },
    { "Head",        4 }, { "Stream",      6 },
    { "RequestWait", 5 }, { "GetWait",     3 }, { "PostWait",    4 },
    { "PutWait",     4 }, { "PatchWait",   4 }, { "DeleteWait",  3 },
    { "HeadWait",    3 },
};

void bta_http_init(JSContext *ctx, JSValue global)
{
    JSValue http = JS_NewObject(ctx);

    for (unsigned i = 0; i < G_N_ELEMENTS(http_missing_names); i++) {
        JS_SetPropertyStr(ctx, http, http_missing_names[i].name,
                          JS_NewCFunction(ctx, http_missing,
                                          http_missing_names[i].name,
                                          http_missing_names[i].arity));
    }
    JS_SetPropertyStr(ctx, global, "Http", http);

    JS_SetPropertyStr(ctx, global, "Multipart",
                      JS_NewCFunction2(ctx, http_missing_construct, "Multipart", 0,
                                       JS_CFUNC_constructor, 0));
    JS_SetPropertyStr(ctx, global, "WebSocket",
                      JS_NewCFunction2(ctx, http_missing_construct, "WebSocket", 0,
                                       JS_CFUNC_constructor, 0));
}

void bta_http_init_worker(JSContext *ctx, JSValue global)
{
    bta_http_init(ctx, global);   /* every name refuses with the package */
}

guint bta_http_pending(void)
{
    return 0;
}

void bta_http_cleanup(void)
{
}

#endif
