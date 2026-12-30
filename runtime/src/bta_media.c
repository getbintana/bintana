/*
 * Video and AudioPlayer, over GStreamer.
 *
 * One playbin3 per player. The Video widget shows its frames through the
 * gtk4paintablesink in a GtkPicture (the documented GTK4/Wayland practice --
 * GstVideoOverlay embedding is X11/GTK3 and does not belong here); an
 * AudioPlayer is the same pipeline with the video branch switched off and no
 * window, which is what an alarm cue or an audio-only RTSP stream wants.
 *
 * GtkVideo was refused for this on purpose: GtkMediaFile takes a GFile and
 * nothing else -- no RTSP URI, no digest credentials, no pipeline to tune --
 * so a camera asking for digest auth has nothing to say to it. Here the
 * credentials travel as User/Password properties, applied to the rtspsrc the
 * playbin builds via the source-setup signal (URI userinfo works too, and
 * loses: it puts the secret in the string every log prints).
 *
 * **One surface, two engines.** Everything a program can touch is written
 * once, below, against a BtaMedia; the pipeline is reached through the
 * engine_* layer, which has a GStreamer version and a version that refuses.
 * That is what keeps the two classes from being two implementations of the
 * same seventeen members -- and what keeps a runtime built without GStreamer
 * from breaking the *designer*: the properties still answer and a .form
 * carrying a Uri still loads, so only playing refuses, naming the package.
 * Optional at build time is the bta_sqlite.c bargain; failing to load a form
 * was never part of it.
 *
 * Only gstreamer-1.0 itself is needed to build: the sink is made by factory
 * name and a plain path becomes a URI with GLib, so neither the video nor the
 * pbutils headers are required.
 *
 * **Three builds of this one file** (bta.h, "runtime parts"):
 *   - `bintana-gui-media`: BTA_HAVE_GST, BTA_PART_MODULE -- the engine, for
 *     the graphical host, Video included;
 *   - `bintana-media`: the same with BTA_HEADLESS -- the engine for the core:
 *     `Media`, its elements and devices, and `AudioPlayer`, with no toolkit
 *     and no `Video`, so a console program can decode, convert and play;
 *   - linked into `bintana-gui` with neither: the refusing half that stands
 *     in when the part is not installed, so a .form naming a Video loads
 *     anyway (and `bintana-meta`'s rows, under BTA_META_ONLY).
 * GStreamer is linked by the two parts and by nothing else.
 */
#include "bta.h"

#include <string.h>

#ifdef BTA_HAVE_GST
#include <gst/gst.h>
#include <glib/gstdio.h>   /* g_stat: Probe.Media's bitrate from the size */
#endif
#ifdef BTA_PART_MODULE
#include <gmodule.h>
#endif

/* The Video control is the graphical host's: the core's part has the player,
 * the elements and the devices, and no toolkit at all. */
#ifndef BTA_HEADLESS
#define MEDIA_VIDEO 1
#endif

#define MEDIA_KEY "bta-media"

/* What a runtime with no engine says, in one place: the sqlite/libsoup
 * wording, and no distribution's package names -- which plugin is missing is
 * named where the engine can actually tell (engine_ensure). */
#define MEDIA_NO_GST                                                        \
    "this runtime was built without GStreamer, so there is no media to "    \
    "play. Install GStreamer's development package and build again -- "     \
    "CMake finds it with pkg-config and prints what it found"

#ifndef BTA_HAVE_GST
/* The refusal of the half with no engine. A build that made the part
 * (BTA_MEDIA_PART) says why the part is not here -- not installed, from
 * another build -- which is what an application's setup that left it out
 * looks like; a build with no GStreamer at all says that. */
static JSValue media_refuse(JSContext *ctx)
{
#if defined(BTA_MEDIA_PART) && !defined(BTA_META_ONLY)
    const char *why = bta_part_error("media");

    return bta_throw_text(ctx, "this runtime has no media engine -- %s",
                          why ? why : "the media part is not loaded");
#else
    return JS_ThrowPlainError(ctx, "%s", MEDIA_NO_GST);
#endif
}
#endif

static JSClassID audioplayer_class_id;
static JSClassID element_class_id;
static JSClassID pad_class_id;
static JSClassID bus_class_id;
static JSClassID device_class_id;

#ifdef MEDIA_VIDEO
static const char *const MEDIA_FIT[] = { "Fill", "Contain", "Cover", "ScaleDown" };
#endif
#ifdef BTA_HAVE_GST
/* Indexed by `GstState` itself: VOID_PENDING is 0 and NULL is 1, which is the
 * off-by-one that makes an array of the four names wrong. */
static const char *const MEDIA_STATES[] = {
    /* GST_STATE_VOID_PENDING */ "",
    /* GST_STATE_NULL         */ "Null",
    /* GST_STATE_READY        */ "Ready",
    /* GST_STATE_PAUSED       */ "Paused",
    /* GST_STATE_PLAYING      */ "Playing",
};
#endif

/* ------------------------------------------------------------------ state
 *
 * One BtaMedia per player. A Video's lives in its GtkPicture's qdata (freed
 * when GTK finalises the picture); an AudioPlayer's is the opaque of its JS
 * object (freed by the finalizer). Both are on media_live so cleanup finds
 * them -- a strong JSValue the collector cannot see must be freed on every
 * exit path, and the pipeline must be stopped before the context dies.
 */

typedef struct BtaMedia {
    bool        is_video;
    JSContext  *ctx;        /* NULL once torn down: touch no JS after */
    GtkWidget  *picture;    /* video only, borrowed: the qdata host */
    char       *declared;   /* Uri as assigned, for the getter */
    char       *uri;        /* effective URI handed to the playbin */
    char       *user;       /* RTSP digest identity; NULL for none */
    char       *pass;       /* never read back (see the getter) */
    GMutex      creds;      /* user/pass: written here, read on GStreamer's thread */
    int         latency;    /* rtspsrc jitterbuffer, ms */
    int         buffering;  /* how full the buffer is, 0..100 (see the getter) */
    double      volume;     /* 0..1 */
    bool        muted;
    bool        loop;
    bool        wants;      /* Play was asked for and has not ended: see Playing */
    bool        at_end;     /* EOS seen: Play seeks back before resuming */
    bool        live;       /* the pipeline said NO_PREROLL: do not buffer-pause */
    bool        audio_fallback; /* an audio sink failed once; play silently */
    bool        attached;   /* video only: showing a sink of the program's (Attach) */
    bool        dead;       /* torn down: the bus callback must not touch */
    JSValue     self;       /* audio only: the keepalive a playing cue holds */
    JSValue     on_ended;   /* audio only, duplicated */
    JSValue     on_error;   /* audio only, duplicated */
#ifdef BTA_HAVE_GST
    GstElement *sink;       /* a Video's own, held: see engine_prime */
    GstElement *playbin;    /* NULL until first use (see engine_ensure) */
    gulong      bus_watch;  /* 0 when unwatched */
#endif
} BtaMedia;

static GList *media_live;

/* ----------------------------------------------------------------- engine
 *
 * The whole of what a pipeline is asked to do, in ten functions. The second
 * version of this block, at the bottom of the file, is what a build without
 * GStreamer gets: the verbs refuse and the questions answer nothing.
 */
static bool   engine_start(JSContext *ctx, BtaMedia *m);
static void   engine_hold(BtaMedia *m);      /* PAUSED, keeping the frame */
static void   engine_park(BtaMedia *m);      /* NULL, forgetting the position */
static bool   engine_seek(JSContext *ctx, BtaMedia *m, double seconds);
static void   engine_uri(BtaMedia *m);       /* push m->uri at the pipeline */
static void   engine_levels(BtaMedia *m);    /* push Volume/Muted at it */
static double engine_position(BtaMedia *m);
static double engine_duration(BtaMedia *m);
static bool   engine_seekable(BtaMedia *m);
static void   engine_teardown(BtaMedia *m);

/* ----------------------------------------------- elements, pads and buses
 *
 * The four verbs of `Media`: an `Element` is one GStreamer element with a
 * reference held, a `Pad` one of its pads, a `Bus` a pipeline's bus with
 * handlers on it. What a wrapper holds is a *reference* and nothing else --
 * two JS objects may point at one element, and dropping them all drops it.
 *
 * Every verb is implemented twice, once against GStreamer and once as the
 * `MEDIA_NO_GST` refusal, the way `engine_*` is; what is shared here is the
 * bookkeeping. `State` answers what was *asked* (never a query, the
 * `Video.Playing` rule), a pipeline asked Playing holds the players'
 * keepalive (`wants`), and a signal delivery on its way is a third thing the
 * console loop is owed.
 */

typedef struct BtaElem BtaElem;

/*
 * One subscription. **The marshal runs on GStreamer's thread**, so it never
 * touches a JSValue: it takes a reference on the subscription, copies the
 * signal's arguments into C, and queues an idle for the main loop, where the
 * handler is read and called. `refs` counts the table's own reference, the
 * closure's (dropped by GLib when the closure goes, which is after the last
 * emission that was already running when it was disconnected -- a disconnect
 * does not wait for another thread's emission), and one per delivery on its
 * way; the count, `elem` and the calls list are under `media_sig_mutex`,
 * because that is the one place two threads meet.
 */
typedef struct ElemSub {
    BtaElem *elem;      /* borrowed; NULL once detached -- a delivery whose
                         * subscription has no element anymore is dropped */
    gchar   *name;      /* the signal's name, owned (the table's key too) */
    gulong   id;        /* the connected handler, 0 when disconnected */
    int      refs;
    JSValue  handler;   /* the current handler, owned */
} ElemSub;

/*
 * A claim: a wrapper's own object, held from C so that a subscription outlives
 * every JS reference to the wrapper (`pipe.Bus.On(…)`'s Bus is nobody's local;
 * a `decodebin` in a local is gone when the function that built the graph
 * returns, and its `pad-added` with it).
 *
 * **The holder is the pipeline's wrapper, which marks it**, so a subscription
 * lives exactly as long as the pipeline's wrapper does: held while it plays
 * (its `self`), collectable once the program lets go of it -- the cycle a
 * handler naming `pipe` makes is one the collector can see and break. A claim
 * held by nobody (`owner` NULL: an element in no pipeline, a pipeline with no
 * wrapper) is the old self-hold, invisible to the collector; `Element.Add`
 * hands such a claim to the pipeline it lands in. Measured before this: every
 * recording of `examples/recorder` left its three Bus wrappers, their watch
 * and the form their handlers named, alive for the life of the process.
 */
typedef struct MediaClaim {
    BtaElem            *owner;  /* borrowed; NULL for a self-hold */
    JSContext          *ctx;
    JSValue             value;  /* the claimant's own object, owned */
    struct MediaClaim **slot;   /* the claimant's pointer to this */
} MediaClaim;

struct BtaElem {
    bool        dead;       /* torn down: a verb may not touch it */
    JSContext  *ctx;        /* NULL once torn down: touch no JS after */
    int         state;      /* index into MEDIA_STATES: what was asked */
    bool        asked;      /* a state outside Null was asked (teardown) */
    bool        hold_play;  /* Playing asked and no EOS/error answered yet */
    bool        hold_preroll; /* ...or Paused asked, its async-done owed (see elem_set_state) */
    bool        hold_subs;  /* a signal is subscribed (On), see below */
    JSValue     self;       /* the play keepalive (see elem_hold_self) */
    MediaClaim *sub_claim;  /* the subscriptions' claim on this wrapper */
    GList      *claims;     /* MediaClaim* this wrapper holds (a pipeline's) */
    GHashTable *signals;    /* name -> ElemSub, made by On */
#ifdef BTA_HAVE_GST
    GstElement *element;    /* one reference; NULL when none was made */
#endif
};

typedef struct BtaPad {
    bool        dead;
    JSContext  *ctx;
#ifdef BTA_HAVE_GST
    GstPad     *pad;        /* one reference */
#endif
} BtaPad;

typedef struct BtaBus {
    bool        dead;
    JSContext  *ctx;
    /* The claim is not a nicety here: `pipe.Bus.On(…)`'s Bus belongs to
     * nobody's local, so without it the object would be collected -- taking
     * its watch and its handlers with it -- on the first idle after the
     * call. It is held by the pipeline's wrapper (see MediaClaim), and the
     * watch holds one more for the length of a dispatch. */
    MediaClaim *claim;
    JSValue     handlers[10];   /* MEDIA_BUS_TYPES order; UNDEFINED for none */
#ifdef BTA_HAVE_GST
    GstBus     *bus;            /* one reference */
    GstElement *pipeline;       /* one reference: whose bus, for the claim */
#endif
} BtaBus;

/* A device the monitor found: one reference, nothing else -- no JSValue, so
 * no gc_mark, and nothing a teardown has to stop. */
typedef struct BtaDevice {
#ifdef BTA_HAVE_GST
    GstDevice  *device;     /* one reference */
#else
    int         unused;
#endif
} BtaDevice;

/* G_GNUC_UNUSED: in the half without GStreamer every use is a G_N_ELEMENTS,
 * a sizeof, and clang says the table is never emitted. */
static const char *const MEDIA_BUS_TYPES[] G_GNUC_UNUSED = {
    "error", "warning", "info", "eos", "buffering", "state-changed",
    "clock-lost", "async-done", "element", "tag"
};
/* One handler slot per kind: a kind added to the list and not to the array
 * would be a write past its end, so the build refuses the mismatch. */
G_STATIC_ASSERT(G_N_ELEMENTS(MEDIA_BUS_TYPES) ==
                G_N_ELEMENTS(((BtaBus *)0)->handlers));

static GList *elements_live;
static GList *buses_live;
static GList *media_calls;      /* deliveries on their way (ElemCall) */
static GMutex media_sig_mutex;
#ifdef BTA_HAVE_GST
static GThread *media_main_thread;   /* who media_init ran on */
#endif

/* The per-half half: what a build without GStreamer compiles as refusals, or
 * as the empty engine it is. Teardowns do engine work only -- a JSValue is
 * freed where its context is known. */
static void elem_teardown(BtaElem *e);
static void pad_teardown(BtaPad *p);
static void bus_teardown(BtaBus *b);
static void media_calls_cleanup(void);

static JSValue media_element(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv);
static JSValue elem_add(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv);
static JSValue elem_link(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv);
static JSValue elem_pad(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv);
static JSValue elem_set(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv);
static JSValue elem_get(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv);
static JSValue elem_eos(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv);
static JSValue elem_seek(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv);
static JSValue elem_on(JSContext *ctx, JSValueConst this_val, int argc,
                       JSValueConst *argv);
static JSValue elem_get_bus(JSContext *ctx, JSValueConst this_val);
static JSValue elem_get_state(JSContext *ctx, JSValueConst this_val);
static JSValue elem_get_duration(JSContext *ctx, JSValueConst this_val);
static JSValue elem_get_position(JSContext *ctx, JSValueConst this_val);
static JSValue elem_set_state(JSContext *ctx, JSValueConst this_val,
                              JSValueConst val);
static JSValue pad_get_name(JSContext *ctx, JSValueConst this_val);
static JSValue pad_get_caps(JSContext *ctx, JSValueConst this_val);
static JSValue pad_link(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv);
static JSValue bus_on(JSContext *ctx, JSValueConst this_val, int argc,
                      JSValueConst *argv);
static JSValue media_devices(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv);
static JSValue device_get_name(JSContext *ctx, JSValueConst this_val);
static JSValue device_get_class(JSContext *ctx, JSValueConst this_val);
static JSValue device_get_modes(JSContext *ctx, JSValueConst this_val);
static JSValue device_get_properties(JSContext *ctx, JSValueConst this_val);
static JSValue device_element(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv);
static JSValue probe_media(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv);

#ifdef BTA_HAVE_GST
static BtaElem *elem_this(JSContext *ctx, JSValueConst this_val)
{
    BtaElem *e = JS_GetOpaque(this_val, element_class_id);

    if (!e) {
        JS_ThrowTypeError(ctx, "not an Element");
        return NULL;
    }
    if (e->dead) {
        JS_ThrowPlainError(ctx, "Element: torn down");
        return NULL;
    }
    return e;
}

static BtaPad *pad_this(JSContext *ctx, JSValueConst this_val)
{
    BtaPad *p = JS_GetOpaque(this_val, pad_class_id);

    if (!p) {
        JS_ThrowTypeError(ctx, "not a Pad");
        return NULL;
    }
    if (p->dead) {
        JS_ThrowPlainError(ctx, "Pad: torn down");
        return NULL;
    }
    return p;
}

static BtaBus *bus_this(JSContext *ctx, JSValueConst this_val)
{
    BtaBus *b = JS_GetOpaque(this_val, bus_class_id);

    if (!b) {
        JS_ThrowTypeError(ctx, "not a Bus");
        return NULL;
    }
    if (b->dead) {
        JS_ThrowPlainError(ctx, "Bus: torn down");
        return NULL;
    }
    return b;
}

/* The players' keepalive, for the same two reasons: a pipeline asked Playing
 * keeps a *console* program alive, and a handler that drops the last
 * reference can no longer free the struct under the dispatch that is
 * running. Invisible to the collector on purpose (see media_hold_self).
 * Playing is the only thing it stands for; a subscription's claim is a
 * MediaClaim, held by the pipeline's wrapper. */
static void elem_hold_self(JSContext *ctx, BtaElem *e, JSValueConst this_val)
{
    if (JS_IsUndefined(e->self))
        e->self = JS_DupValue(ctx, this_val);
}

/* Whatever this releases may be the last reference to the object, which
 * finalises the wrapper and frees `e`: the caller must not touch it
 * afterwards. */
static void elem_release_if_idle(BtaElem *e)
{
    JSValue self;

    if (e->hold_play)
        return;
    self = e->self;
    if (JS_IsUndefined(self))
        return;
    e->self = JS_UNDEFINED;
    JS_FreeValue(e->ctx, self);
}
#endif /* BTA_HAVE_GST */

/* ------------------------------------------------------------------ claims
 *
 * See MediaClaim. Four moves: make one, take one back (answering the value
 * for the caller to free outside any walk), forget one in the claimant's own
 * finaliser (the value *is* the object being finalised), and let every claim
 * an owner holds go in the owner's finaliser.
 */
#ifdef BTA_HAVE_GST
static void media_claim_make(JSContext *ctx, MediaClaim **slot, BtaElem *owner,
                             JSValueConst obj)
{
    MediaClaim *c;

    if (*slot)
        return;
    c        = g_new0(MediaClaim, 1);
    c->owner = owner;
    c->ctx   = ctx;
    c->value = JS_DupValue(ctx, obj);
    c->slot  = slot;
    *slot    = c;
    if (owner)
        owner->claims = g_list_prepend(owner->claims, c);
}

/* A self-held claim moves to an owner that has turned up (Element.Add). */
static void media_claim_rehome(MediaClaim *c, BtaElem *owner)
{
    if (!c || c->owner || !owner)
        return;
    c->owner      = owner;
    owner->claims = g_list_prepend(owner->claims, c);
}
#endif

static JSValue media_claim_take(MediaClaim **slot, JSContext **ctx)
{
    MediaClaim *c = *slot;
    JSValue     v;

    if (!c)
        return JS_UNDEFINED;
    if (c->owner)
        c->owner->claims = g_list_remove(c->owner->claims, c);
    *slot = NULL;
    v     = c->value;
    if (ctx)
        *ctx = c->ctx;
    g_free(c);
    return v;
}

#ifdef BTA_HAVE_GST
/* May finalise the claimant: the caller's last line. */
static void media_claim_drop(MediaClaim **slot)
{
    JSContext *ctx = NULL;
    JSValue    v   = media_claim_take(slot, &ctx);

    if (ctx)
        JS_FreeValue(ctx, v);
}
#endif

static void media_claim_forget(MediaClaim **slot)
{
    (void)media_claim_take(slot, NULL);
}

static void media_claims_release(JSRuntime *rt, BtaElem *owner)
{
    GList *list = owner->claims;

    owner->claims = NULL;
    for (GList *l = list; l; l = l->next) {
        MediaClaim *c = l->data;

        c->owner = NULL;
        *c->slot = NULL;
    }
    /* Detached first, freed second: a claimant finalised here finds its slot
     * empty and leaves the list alone. */
    for (GList *l = list; l; l = l->next) {
        MediaClaim *c = l->data;

        JS_FreeValueRT(rt, c->value);
        g_free(c);
    }
    g_list_free(list);
}

static void elem_sub_unref(ElemSub *sub)
{
    g_mutex_lock(&media_sig_mutex);
    if (--sub->refs > 0) {
        g_mutex_unlock(&media_sig_mutex);
        return;
    }
    g_mutex_unlock(&media_sig_mutex);
    g_free(sub->name);
    g_free(sub);
}

/* Cut a subscription from its element, under the lock the marshal reads it
 * with: a delivery that has not yet taken its reference sees NULL and goes. */
static void elem_sub_detach(ElemSub *sub)
{
    g_mutex_lock(&media_sig_mutex);
    sub->elem = NULL;
    g_mutex_unlock(&media_sig_mutex);
}

/* Detach every subscription and let the table go. **No JSValue is freed
 * here**: both callers free the handlers where their context is known --
 * with the runtime during finalisation (`JS_FreeValueRT`), with the context
 * during console cleanup -- and both do it before this runs, so a delivery
 * still on its way finds its subscriptions with `elem` cleared and nothing
 * to call. */
static void elem_signals_destroy(BtaElem *e)
{
    GHashTableIter it;
    gpointer       key;
    gpointer       val;

    if (!e->signals)
        return;
    g_hash_table_iter_init(&it, e->signals);
    while (g_hash_table_iter_next(&it, &key, &val)) {
        ElemSub *sub = val;

        elem_sub_detach(sub);
#ifdef BTA_HAVE_GST
        /* May drop the closure's reference; the table's is still held. */
        if (sub->id && e->element)
            g_signal_handler_disconnect(e->element, sub->id);
#endif
        sub->id = 0;
        g_hash_table_iter_remove(&it);
        elem_sub_unref(sub);   /* the table's own reference */
    }
    g_hash_table_destroy(e->signals);
    e->signals = NULL;
}

/* ------------------------------------------------------------------ shared
 *
 * The tables are the published surface. Both classes point at the same
 * functions -- the resolver below answers for either -- so there is one
 * implementation of Uri, Volume, Seek and the rest, not two that drift.
 * tests/api/Check.js reads these tables out of the file text.
 */

static JSValue media_get_uri(JSContext *ctx, JSValueConst this_val);
static JSValue media_set_uri(JSContext *ctx, JSValueConst this_val, JSValueConst val);
static JSValue media_get_user(JSContext *ctx, JSValueConst this_val);
static JSValue media_set_user(JSContext *ctx, JSValueConst this_val, JSValueConst val);
static JSValue media_get_password(JSContext *ctx, JSValueConst this_val);
static JSValue media_set_password(JSContext *ctx, JSValueConst this_val, JSValueConst val);
static JSValue media_get_latency(JSContext *ctx, JSValueConst this_val);
static JSValue media_set_latency(JSContext *ctx, JSValueConst this_val, JSValueConst val);
static JSValue media_get_volume(JSContext *ctx, JSValueConst this_val);
static JSValue media_set_volume(JSContext *ctx, JSValueConst this_val, JSValueConst val);
static JSValue media_get_muted(JSContext *ctx, JSValueConst this_val);
static JSValue media_set_muted(JSContext *ctx, JSValueConst this_val, JSValueConst val);
static JSValue media_get_loop(JSContext *ctx, JSValueConst this_val);
static JSValue media_set_loop(JSContext *ctx, JSValueConst this_val, JSValueConst val);
static JSValue media_get_buffering(JSContext *ctx, JSValueConst this_val);
static JSValue media_get_position(JSContext *ctx, JSValueConst this_val);
static JSValue media_get_duration(JSContext *ctx, JSValueConst this_val);
static JSValue media_get_playing(JSContext *ctx, JSValueConst this_val);
static JSValue media_get_seekable(JSContext *ctx, JSValueConst this_val);
static JSValue media_play(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue media_pause(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue media_stop(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue media_seek(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);

#ifdef MEDIA_VIDEO
/* The five that need the widget rather than the player. */
static JSValue video_get_fit(JSContext *ctx, JSValueConst this_val);
static JSValue video_set_fit(JSContext *ctx, JSValueConst this_val, JSValueConst val);
static JSValue media_get_available(JSContext *ctx, JSValueConst this_val);
static JSValue video_get_source_width(JSContext *ctx, JSValueConst this_val);
static JSValue video_get_source_height(JSContext *ctx, JSValueConst this_val);
static JSValue video_save(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue video_attach(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);

static const JSCFunctionListEntry video_props[] = {
    /* Uri -> string
     *   what to play: a URI (`file://`, `http(s)://`, `rtsp://`) **or a plain
     *   local path**, which is turned into one. One property for both, so
     *   there is nothing to disagree. Setting it stops whatever was playing
     */
    JS_CGETSET_DEF("Uri",          media_get_uri,      media_set_uri),
    /* User -> string
     *   RTSP digest identity, applied to the source the playbin builds. `""`
     *   for none
     */
    JS_CGETSET_DEF("User",         media_get_user,     media_set_user),
    /* Password -> string
     *   the secret beside it. **Write-only**: it reads back `""` and is never
     *   serialised, so no `.form` carries it in clear text
     */
    JS_CGETSET_DEF("Password",     media_get_password, media_set_password),
    /* Latency -> number
     *   ms the RTSP jitterbuffer may hold. Default `2000`, the source's own.
     *   Read when the source is built, so a change lands on the next `Play`
     *   from a stopped player
     */
    JS_CGETSET_DEF("Latency",      media_get_latency,  media_set_latency),
    /* Volume -> number
     *   `0`…`1`. Default `1`
     */
    JS_CGETSET_DEF("Volume",       media_get_volume,   media_set_volume),
    /* Muted -> boolean
     *   silence without touching `Volume`, so unmuting comes back to where it
     *   was
     */
    JS_CGETSET_DEF("Muted",        media_get_muted,    media_set_muted),
    /* Loop -> boolean
     *   reseek instead of ending. A live stream cannot seek, so it ends
     *   anyway
     */
    JS_CGETSET_DEF("Loop",         media_get_loop,     media_set_loop),
    /* Fit -> string
     *   `Fill` `Contain` `Cover` `ScaleDown`, as a
     *   [`Picture`](docs/reference/widgets/Picture.md)'s. Default `"Contain"`
     */
    JS_CGETSET_DEF("Fit",          video_get_fit,      video_set_fit),
    /* Available
     *   whether **this machine** could play a clip: GStreamer's base plugins
     *   **and** the `gtk4paintablesink` element that puts frames in a
     *   `GtkPicture`. `Widget.Available("Video")` is the same answer asked of
     *   the class, and it is the one a palette asks before offering the
     *   control. `false` also on a runtime built without GStreamer
     */
    JS_CGETSET_DEF("Available",    media_get_available, NULL),
    /* Buffering
     *   how full the buffer is, `0`…`100`. `100` is nothing to wait for — a
     *   local file never says otherwise — and less is a stream refilling,
     *   which **holds the picture while `Playing` stays true**. It is
     *   [`ProgressBar.Value`](docs/reference/widgets/ProgressBar.md)'s range,
     *   since that is where a form puts it
     */
    JS_CGETSET_DEF("Buffering",    media_get_buffering, NULL),
    /* Position
     *   seconds in, `0` when unknown — which includes playing live
     */
    JS_CGETSET_DEF("Position",     media_get_position, NULL),
    /* Duration
     *   seconds long, `-1` while unknown — which is always, on a live stream
     */
    JS_CGETSET_DEF("Duration",     media_get_duration, NULL),
    /* Playing
     *   whether it is going — what `Play` asked for, until `Pause`, `Stop`,
     *   the end or an error. **Not a sample of the pipeline**, which reads as
     *   stopped mid-loop and mid-rebuffer
     */
    JS_CGETSET_DEF("Playing",      media_get_playing,  NULL),
    /* Seekable
     *   whether `Seek` has anything to work on. Answered once the stream is
     *   known, not with the first frame
     */
    JS_CGETSET_DEF("Seekable",     media_get_seekable, NULL),
    /* SourceWidth
     *   the clip's own width, `0` until a frame has been decoded —
     *   `Picture`'s spelling
     */
    JS_CGETSET_DEF("SourceWidth",  video_get_source_width,  NULL),
    /* SourceHeight
     *   the clip's own height
     */
    JS_CGETSET_DEF("SourceHeight", video_get_source_height, NULL),
    /* Play()
     *   plays, and replays from the top after `Ended`. **Refused with no
     *   `Uri`**
     */
    JS_CFUNC_DEF("Play",  0, media_play),
    /* Pause()
     *   holds the frame and the position
     */
    JS_CFUNC_DEF("Pause", 0, media_pause),
    /* Stop()
     *   parks it: back to no state, the position forgotten
     */
    JS_CFUNC_DEF("Stop",  0, media_stop),
    /* Seek(seconds)
     *   jumps there. **Refused on a stream that cannot seek**, naming it
     */
    JS_CFUNC_DEF("Seek",  1, media_seek),
    /* Save(path)
     *   the frame on screen as a PNG —
     *   [`DrawingArea.Save`](docs/reference/widgets/DrawingArea.md)'s
     *   spelling. **Refused before anything has been decoded**
     */
    JS_CFUNC_DEF("Save",  1, video_save),
    /* Attach(sink)
     *   shows the frames of a pipeline the program built, instead of its own
     *   `Uri`: `sink` is a `gtk4paintablesink` from `Media.Element`. The
     *   Video's own playback stops, `SourceWidth`, `SourceHeight` and `Save`
     *   answer for the attached frames, and the next `Play` goes back to
     *   `Uri`. `Attach(null)` lets go and leaves the control empty. It
     *   follows the pipeline and does not drive it: starting, stopping and
     *   errors are the pipeline's `State` and `Bus`, and dropping the
     *   pipeline leaves its last frame up. It is how a form shows a camera
     *   while the same pipeline records it: the device's `Element()` (see
     *   `Media.Devices`), a `tee`, and a `queue` before each branch
     */
    JS_CFUNC_DEF("Attach", 1, video_attach),
};
#endif /* MEDIA_VIDEO */

static JSValue audio_get_onended(JSContext *ctx, JSValueConst this_val);
static JSValue audio_set_onended(JSContext *ctx, JSValueConst this_val, JSValueConst val);
static JSValue audio_get_onerror(JSContext *ctx, JSValueConst this_val);
static JSValue audio_set_onerror(JSContext *ctx, JSValueConst this_val, JSValueConst val);

/* type AudioPlayer */
static const JSCFunctionListEntry audioplayer_props[] = {
    /* Uri
     *   what to play: a URI (`file://`, `http(s)://`, `rtsp://`) **or a plain
     *   local path**, which is turned into one. One property for both, so
     *   there is nothing to disagree. Setting it stops whatever was playing
     */
    JS_CGETSET_DEF("Uri",      media_get_uri,      media_set_uri),
    /* User
     *   RTSP digest identity, applied to the source the playbin builds. `""`
     *   for none
     */
    JS_CGETSET_DEF("User",     media_get_user,     media_set_user),
    /* Password
     *   the secret beside it. **Write-only**: it reads back `""` and is never
     *   serialised, so no `.form` carries it in clear text
     */
    JS_CGETSET_DEF("Password", media_get_password, media_set_password),
    /* Latency
     *   ms the RTSP jitterbuffer may hold. Default `2000`, the source's own.
     *   Read when the source is built, so a change lands on the next `Play`
     *   from a stopped player
     */
    JS_CGETSET_DEF("Latency",  media_get_latency,  media_set_latency),
    /* Volume
     *   `0`…`1`. Default `1`
     */
    JS_CGETSET_DEF("Volume",   media_get_volume,   media_set_volume),
    /* Muted
     *   silence without touching `Volume`, so unmuting comes back to where it
     *   was
     */
    JS_CGETSET_DEF("Muted",    media_get_muted,    media_set_muted),
    /* Loop
     *   reseek instead of ending. A live stream cannot seek, so it ends
     *   anyway
     */
    JS_CGETSET_DEF("Loop",     media_get_loop,     media_set_loop),
    /* Buffering
     *   how full the buffer is, `0`…`100`. `100` is nothing to wait for — a
     *   local file never says otherwise — and less is a stream refilling,
     *   which **holds the sound while `Playing` stays true**. It is
     *   [`ProgressBar.Value`](docs/reference/widgets/ProgressBar.md)'s range,
     *   since that is where a form puts it
     */
    JS_CGETSET_DEF("Buffering", media_get_buffering, NULL),
    /* Position
     *   seconds in, `0` when unknown — which includes playing live
     */
    JS_CGETSET_DEF("Position", media_get_position, NULL),
    /* Duration
     *   seconds long, `-1` while unknown — which is always, on a live stream
     */
    JS_CGETSET_DEF("Duration", media_get_duration, NULL),
    /* Playing
     *   whether it is going — what `Play` asked for, until `Pause`, `Stop`,
     *   the end or an error. **Not a sample of the pipeline**, which reads as
     *   stopped mid-loop and mid-rebuffer
     */
    JS_CGETSET_DEF("Playing",  media_get_playing,  NULL),
    /* Seekable
     *   whether `Seek` has anything to work on. Answered once the stream is
     *   known, not when playing starts
     */
    JS_CGETSET_DEF("Seekable", media_get_seekable, NULL),
    /* OnEnded
     *   assign `() => …`, called when it plays to the end; `null` takes it
     *   off. **Anything else is refused where it is assigned**, rather than
     *   silently never called
     */
    JS_CGETSET_DEF("OnEnded",  audio_get_onended,  audio_set_onended),
    /* OnError
     *   assign `(message, kind) => …`; the same rule. `kind` is `NotFound`,
     *   `NotAuthorized`, `Unreachable`, `Decode` or `Error`, as a `Video`'s is
     */
    JS_CGETSET_DEF("OnError",  audio_get_onerror,  audio_set_onerror),
    /* Play()
     *   plays, and replays from the top after it ended. **Refused with no
     *   `Uri`**
     */
    JS_CFUNC_DEF("Play",  0, media_play),
    /* Pause()
     *   holds the position
     */
    JS_CFUNC_DEF("Pause", 0, media_pause),
    /* Stop()
     *   parks it: back to no state, the position forgotten
     */
    JS_CFUNC_DEF("Stop",  0, media_stop),
    /* Seek(seconds)
     *   jumps there. **Refused on a stream that cannot seek**, naming it
     */
    JS_CFUNC_DEF("Seek",  1, media_seek),
};

/* ------------------------------------------------------------- lifetime */

static BtaMedia *media_new(JSContext *ctx, bool is_video)
{
    BtaMedia *m = g_new0(BtaMedia, 1);

    m->ctx      = ctx;
    m->is_video = is_video;
    m->latency   = 2000;     /* rtspsrc's own default */
    m->buffering = 100;      /* nothing to wait for until a stream says so */
    m->volume    = 1.0;
    m->self     = JS_UNDEFINED;
    m->on_ended = JS_UNDEFINED;
    m->on_error = JS_UNDEFINED;
    g_mutex_init(&m->creds);
    media_live  = g_list_prepend(media_live, m);
    return m;
}

static void media_teardown(BtaMedia *m)
{
    if (!m || m->dead)
        return;
    m->dead  = true;
    m->wants = false;
    media_live = g_list_remove(media_live, m);
    engine_teardown(m);
    m->ctx = NULL;
    /* The keepalive is deliberately *not* released here: cleanup runs while
     * the context is still alive, and dropping the last reference to a JS
     * object from inside a walk over media_live would finalise the struct
     * the walk is holding. JS_FreeContext reclaims it a moment later. */
}

static void media_free(BtaMedia *m)
{
    if (!m)
        return;
    g_mutex_clear(&m->creds);
    g_free(m->declared);
    g_free(m->uri);
    g_free(m->user);
    g_free(m->pass);
    g_free(m);
}

/* The qdata destroy: no JS here -- GTK finalises on its own time, possibly
 * while the context is already gone. teardown stops the engine; the struct
 * (which holds no JSValue for a Video) is simply freed. */
#ifdef MEDIA_VIDEO
static void media_qdata_free(gpointer data)
{
    BtaMedia *m = data;

    media_teardown(m);
    media_free(m);
}
#endif

/*
 * A playing AudioPlayer holds a reference to its own JS object.
 *
 * Without it a cue is a local variable, and the whole point of a cue is that
 * nobody keeps it: `function ding() { const a = new AudioPlayer(); ...
 * a.Play(); }` returned, the refcount hit zero, the finalizer stopped the
 * pipeline, and *nothing was heard* -- while the documentation said a player
 * left playing keeps the program alive. It also closed the one way a handler
 * could crash the runtime: with the object alive for the length of the emit,
 * an OnEnded that drops the last reference can no longer free the struct
 * under the callback that is emitting.
 *
 * Invisible to the collector on purpose (nothing in gc_mark): it is the
 * pipeline's claim on the object, not a reference the object owns, and a
 * cycle detector that could see it would collect exactly what it protects.
 */
static void media_hold_self(JSContext *ctx, BtaMedia *m, JSValueConst this_val)
{
    if (m->is_video || !JS_IsUndefined(m->self))
        return;
    m->self = JS_DupValue(ctx, this_val);
}

/* Whatever this releases may be the last reference, so the caller must not
 * touch m afterwards. From a JS method that is free -- the caller's own
 * reference is on the stack -- and from the bus it is the last line. */
static void media_drop_self(BtaMedia *m)
{
    JSValue self = m->self;

    if (JS_IsUndefined(self))
        return;
    m->self = JS_UNDEFINED;
    JS_FreeValue(m->ctx, self);
}

/* --------------------------------------------------------------- resolver */

static const char *media_who(BtaMedia *m)
{
    return m->is_video ? "Video" : "AudioPlayer";
}

/* Either class, one accessor family: an AudioPlayer answers from its opaque,
 * a Video from the qdata of the GtkPicture the widget wraps. */
static BtaMedia *media_this(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = JS_GetOpaque(this_val, audioplayer_class_id);

    if (!m) {
#ifdef MEDIA_VIDEO
        BtaWidget *w = bta_this(ctx, this_val);

        if (!w)
            return NULL;
        m = g_object_get_data(G_OBJECT(w->gtk), MEDIA_KEY);
        if (!m) {
            JS_ThrowPlainError(ctx, "Video: no player behind this control");
            return NULL;
        }
#else
        JS_ThrowTypeError(ctx, "not an AudioPlayer");
        return NULL;
#endif
    }
    if (m->dead) {
        JS_ThrowPlainError(ctx, "%s: torn down", media_who(m));
        return NULL;
    }
    return m;
}

/* A URI or a plain path: playbin wants the former, a person writes the
 * latter, so one property takes both rather than two properties sharing one
 * pipeline (the Caption trap: two names for one thing end up disagreeing).
 * GLib and not gst_filename_to_uri, which is the same walk (canonicalise
 * against the working directory, then convert) and would tie a plain string
 * to the engine being there. */
static char *media_effective_uri(JSContext *ctx, const char *s)
{
    if (strstr(s, "://"))
        return g_strdup(s);

    char   *abs = g_canonicalize_filename(s, NULL);
    GError *err = NULL;
    char   *uri = g_filename_to_uri(abs, NULL, &err);

    g_free(abs);
    if (!uri) {
        JS_ThrowTypeError(ctx, "Uri: '%s' is neither a URI nor a local path (%s)",
                          s, err ? bta_gerror_text(err) : "and cannot be turned into one");
        g_clear_error(&err);
        return NULL;
    }
    return uri;
}

/* ------------------------------------------------------------ properties */

static JSValue media_get_uri(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_NewString(ctx, m->declared ? m->declared : "");
}

static JSValue media_set_uri(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaMedia   *m = media_this(ctx, this_val);
    const char *s;
    char       *eff = NULL;

    if (!m)
        return JS_EXCEPTION;
    s = bta_to_text(ctx, val, "Uri");
    if (!s)
        return JS_EXCEPTION;
    if (*s && !(eff = media_effective_uri(ctx, s))) {
        JS_FreeCString(ctx, s);
        return JS_EXCEPTION;
    }

    /* Setting Uri stops whatever was playing: a pipeline keeps no queue. */
    engine_park(m);
    m->wants     = false;
    m->at_end    = false;
    m->buffering = 100;
    g_free(m->declared);
    g_free(m->uri);
    m->declared = g_strdup(s);
    m->uri      = eff;   /* NULL when cleared */
    JS_FreeCString(ctx, s);
    engine_uri(m);
    media_drop_self(m);
    return JS_UNDEFINED;
}

static JSValue media_get_user(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_NewString(ctx, m->user ? m->user : "");
}

/* The lock is not ceremony: source-setup runs on whatever thread the playbin
 * built its source on, and a setter freeing the old string there is a free
 * under a reader. */
static JSValue media_set_user(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaMedia   *m = media_this(ctx, this_val);
    const char *s;

    if (!m)
        return JS_EXCEPTION;
    s = bta_to_text(ctx, val, "User");
    if (!s)
        return JS_EXCEPTION;
    g_mutex_lock(&m->creds);
    g_free(m->user);
    m->user = *s ? g_strdup(s) : NULL;
    g_mutex_unlock(&m->creds);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/* Write-only on purpose: a password that read back would be serialised into
 * the .form in clear text on the next save. The setter keeps it for the next
 * source-setup; the getter answers nothing, which is also what the
 * serialiser compares a fresh control against, so it is never written. */
static JSValue media_get_password(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_NewString(ctx, "");
}

static JSValue media_set_password(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaMedia   *m = media_this(ctx, this_val);
    const char *s;

    if (!m)
        return JS_EXCEPTION;
    s = bta_to_text(ctx, val, "Password");
    if (!s)
        return JS_EXCEPTION;
    g_mutex_lock(&m->creds);
    g_free(m->pass);
    m->pass = *s ? g_strdup(s) : NULL;
    g_mutex_unlock(&m->creds);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue media_get_latency(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, m->latency);
}

static JSValue media_set_latency(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaMedia *m = media_this(ctx, this_val);
    int32_t   v;

    if (!m)
        return JS_EXCEPTION;
    if (!bta_to_int(ctx, val, "Latency", &v))
        return JS_EXCEPTION;
    if (v < 0)
        return JS_ThrowRangeError(ctx, "Latency: %d is negative", v);
    m->latency = v;
    return JS_UNDEFINED;
}

static JSValue media_get_volume(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_NewFloat64(ctx, m->volume);
}

static JSValue media_set_volume(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaMedia *m = media_this(ctx, this_val);
    double    v;

    if (!m)
        return JS_EXCEPTION;
    if (!bta_to_number(ctx, val, "Volume", &v))
        return JS_EXCEPTION;
    if (!(v >= 0.0 && v <= 1.0))
        return JS_ThrowRangeError(ctx, "Volume: %g is not between 0 and 1", v);
    m->volume = v;
    engine_levels(m);
    return JS_UNDEFINED;
}

static JSValue media_get_muted(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, m->muted);
}

static JSValue media_set_muted(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    m->muted = JS_ToBool(ctx, val) > 0;
    engine_levels(m);
    return JS_UNDEFINED;
}

static JSValue media_get_loop(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, m->loop);
}

static JSValue media_set_loop(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    m->loop = JS_ToBool(ctx, val) > 0;
    return JS_UNDEFINED;
}

/*
 * How full the buffer is, `0`…`100`.
 *
 * `100` is nothing to wait for -- a local file never says otherwise -- and
 * less than that is a stream refilling, which is the one thing that holds
 * playback while `Playing` stays true. Polled rather than announced: it
 * changes per cent, several times a second, and a form showing it is already
 * reading `Position` on a `Timer`. The range is `ProgressBar.Value`'s on
 * purpose, since that is what a form puts it in.
 */
static JSValue media_get_buffering(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, m->buffering);
}

static JSValue media_get_position(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_NewFloat64(ctx, engine_position(m));
}

static JSValue media_get_duration(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    /* -1 is live or unknown: a stream with no end has no length to report. */
    return JS_NewFloat64(ctx, engine_duration(m));
}

/*
 * What Play asked for, and not what the pipeline is doing this millisecond.
 *
 * Asking the pipeline was wrong twice over: a flushing seek -- which is what
 * Loop is -- reads back as not-PLAYING for as long as the sinks are
 * re-prerolling, and so does a network stream refilling its buffer. The
 * console loop asks this to know whether anything is still owed an answer, so
 * a looping cue used to end the program at a loop boundary, at random (a
 * 0.3 s clip on loop exited after 2.5 s, 4.3 s, 4.6 s -- never the same
 * twice). Play sets it; Pause, Stop, the end and an error clear it.
 */
static JSValue media_get_playing(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, m->wants);
}

static JSValue media_get_seekable(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = media_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, engine_seekable(m));
}

/* ----------------------------------------------------------------- verbs */

static JSValue media_play(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    BtaMedia *m = media_this(ctx, this_val);

    (void)argc; (void)argv;
    if (!m)
        return JS_EXCEPTION;
    if (!m->declared || !*m->declared)
        return JS_ThrowTypeError(ctx, "Play: nothing to play -- set Uri first");
    if (!engine_start(ctx, m))
        return JS_EXCEPTION;
    m->wants = true;
    media_hold_self(ctx, m, this_val);
    return JS_UNDEFINED;
}

static JSValue media_pause(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    BtaMedia *m = media_this(ctx, this_val);

    (void)argc; (void)argv;
    if (!m)
        return JS_EXCEPTION;
    engine_hold(m);
    m->wants = false;
    media_drop_self(m);
    return JS_UNDEFINED;
}

static JSValue media_stop(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    BtaMedia *m = media_this(ctx, this_val);

    (void)argc; (void)argv;
    if (!m)
        return JS_EXCEPTION;
    engine_park(m);
    m->wants     = false;
    m->at_end    = false;
    /* Parking drops the buffer with the state; Pause keeps both. */
    m->buffering = 100;
    media_drop_self(m);
    return JS_UNDEFINED;
}

static JSValue media_seek(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    BtaMedia *m = media_this(ctx, this_val);
    double    sec;

    (void)argc;
    if (!m)
        return JS_EXCEPTION;
    if (!bta_to_number(ctx, argv[0], "Seek", &sec))
        return JS_EXCEPTION;
    if (!(sec >= 0))
        return JS_ThrowRangeError(ctx, "Seek: %g is negative", sec);
    /* The engine owns the refusal, both of them: a live stream cannot seek,
     * and a runtime with no engine says which package is missing instead. */
    if (!engine_seek(ctx, m, sec))
        return JS_EXCEPTION;
    m->at_end = false;
    return JS_UNDEFINED;
}

#ifdef MEDIA_VIDEO
/* ------------------------------------------------------- the widget's own */

static JSValue video_get_fit(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);

    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, MEDIA_FIT[gtk_picture_get_content_fit(GTK_PICTURE(w->gtk))]);
}

static JSValue video_set_fit(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget  *w = bta_this(ctx, this_val);
    const char *name;
    int         which = -1;

    if (!w)
        return JS_EXCEPTION;
    name = JS_ToCString(ctx, val);
    if (!name)
        return JS_EXCEPTION;
    for (int i = 0; i < 4; i++)
        if (!g_ascii_strcasecmp(name, MEDIA_FIT[i]))
            which = i;
    if (which < 0) {
        JSValue e = JS_ThrowRangeError(ctx,
            "Fit: '%s' is not Fill, Contain, Cover or ScaleDown", name);
        JS_FreeCString(ctx, name);
        return e;
    }
    JS_FreeCString(ctx, name);
    gtk_picture_set_content_fit(GTK_PICTURE(w->gtk), (GtkContentFit)which);
    return JS_UNDEFINED;
}

/* The clip's own size, the way Picture answers for a photograph: from the
 * paintable, so it is the frame's and not the control's. `0` until something
 * has been decoded -- there is nothing to measure before that. */
static int video_intrinsic(BtaWidget *w, bool height)
{
    GdkPaintable *p = gtk_picture_get_paintable(GTK_PICTURE(w->gtk));

    if (!p)
        return 0;
    return height ? gdk_paintable_get_intrinsic_height(p)
                  : gdk_paintable_get_intrinsic_width(p);
}

/*
 * The instance's answer, read off the class row so it and
 * `Widget.Available("Video")` cannot come to disagree -- one declaration, in
 * the table, where the class says everything else about itself (Terminal's
 * `Available` is the same shape).
 */
static JSValue media_get_available(JSContext *ctx, JSValueConst this_val)
{
    if (!bta_this(ctx, this_val))
        return JS_EXCEPTION;

    return JS_NewBool(ctx, bta_class_runnable(bta_class_find("Video")));
}

static JSValue video_get_source_width(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);

    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, video_intrinsic(w, false));
}

static JSValue video_get_source_height(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);

    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, video_intrinsic(w, true));
}

/*
 * The frame on screen, into a PNG -- `DrawingArea.Save`'s spelling, for the
 * viewer that wants a still of what it is showing.
 *
 * Two ways to get one, because a paintable is not obliged to be a texture:
 * the sink's current image usually *is* one and is written straight out;
 * anything else is rendered through the window's own renderer, which is the
 * only way to rasterise a render node and needs the control to be in a
 * window that has one.
 */
static JSValue video_save(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);

    if (!w)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Save expects (path)");

    const char *path = bta_file_path(ctx, argv[0], "Video.Save");

    if (!path)
        return JS_EXCEPTION;

    GdkPaintable *live  = gtk_picture_get_paintable(GTK_PICTURE(w->gtk));
    GdkPaintable *image = live ? gdk_paintable_get_current_image(live) : NULL;
    GdkTexture   *tex   = NULL;
    JSValue       r     = JS_UNDEFINED;

    if (!image) {
        r = JS_ThrowPlainError(ctx,
            "Save: there is no frame yet -- nothing has been decoded");
        goto out;
    }
    if (GDK_IS_TEXTURE(image)) {
        tex = g_object_ref(GDK_TEXTURE(image));
    } else {
        int          iw  = gdk_paintable_get_intrinsic_width(image);
        int          ih  = gdk_paintable_get_intrinsic_height(image);
        GtkNative   *nat = gtk_widget_get_native(w->gtk);
        GskRenderer *ren = nat ? gtk_native_get_renderer(nat) : NULL;

        if (iw <= 0 || ih <= 0) {
            r = JS_ThrowPlainError(ctx,
                "Save: there is no frame yet -- nothing has been decoded");
            goto out;
        }
        if (!ren) {
            r = JS_ThrowPlainError(ctx,
                "Save: a frame that is not a texture can only be written from "
                "a control in a window that is on screen");
            goto out;
        }

        GtkSnapshot *snap = gtk_snapshot_new();

        gdk_paintable_snapshot(image, snap, iw, ih);

        GskRenderNode *node = gtk_snapshot_free_to_node(snap);

        if (node) {
            tex = gsk_renderer_render_texture(ren, node, NULL);
            gsk_render_node_unref(node);
        }
        if (!tex) {
            r = JS_ThrowPlainError(ctx, "Save: the frame could not be drawn");
            goto out;
        }
    }
    if (!gdk_texture_save_to_png(tex, path))
        r = bta_throw_text(ctx, "Save: cannot write '%s'", path);

out:
    if (tex)
        g_object_unref(tex);
    if (image)
        g_object_unref(image);
    JS_FreeCString(ctx, path);
    return r;
}

/* ------------------------------------------------------------ the control */

static void build_video(BtaWidget *w)
{
    BtaMedia *m;

    w->gtk = gtk_picture_new();

    /* A picture with nothing in it asks for no room at all, which inside a
     * Fixed is a control one cannot select -- the Picture mold. */
    gtk_widget_set_size_request(w->gtk, 32, 32);

    /* The player exists even where the engine does not: its properties are
     * what a .form assigns and what the designer reads back. */
    m = media_new(w->ctx, true);
    m->picture = w->gtk;
    g_object_set_data_full(G_OBJECT(w->gtk), MEDIA_KEY, m, media_qdata_free);
}

static const char *video_options(const char *prop)
{
    return !strcmp(prop, "Fit") ? "Fill,Contain,Cover,ScaleDown" : NULL;
}

/* ------------------------------------------------------------ availability */
/*
 * **Whether this machine could play a Video**, which is not a question the
 * build answers: GStreamer can be linked in and its registry still lack the
 * `gtk4paintablesink` element that puts frames in a `GtkPicture` -- a runner
 * with the base plugins and without gst-plugins-rs is exactly that shape.
 * A palette is who asks, before anything is played, and
 * `Widget.Available("Video")` is the word; `Video.Available` is the same
 * answer from an instance.
 *
 * Cached, because the first question pays for the plugin registry -- 6 ms with
 * the cache warm and 573 ms without it (measured, and the reason
 * `engine_ensure` initialises GStreamer lazily).  A process cannot grow a
 * plugin while it runs, so the answer is asked once.
 *
 * `gst_element_factory_find` and not `_make`: this asks whether the pipeline
 * *could* be built, and constructing a playbin to throw away is a heavier
 * answer to the same question.  `AudioPlayer` is deliberately not part of it --
 * sound needs no window and no sink, so a machine this answers `false` for can
 * still play a cue.
 */
#ifndef BTA_HAVE_GST
static bool video_available(void)
{
    return false;
}
#else
static bool video_available(void)
{
    static int answer = -1;

    if (answer < 0) {
        GstElementFactory *play;
        GstElementFactory *sink;

        /* The same lazy init `engine_ensure` does: the registry cannot be
         * asked before it. */
        gst_init(NULL, NULL);

        play = gst_element_factory_find("playbin3");
        if (!play)
            play = gst_element_factory_find("playbin");
        sink = gst_element_factory_find("gtk4paintablesink");

        answer = (play && sink) ? 1 : 0;
        if (play)
            gst_object_unref(play);
        if (sink)
            gst_object_unref(sink);
    }
    return answer == 1;
}
#endif

static void media_register(void)
{
    const BtaClass rows[] = {
        /* Ended()
         *   the clip ran out. It leaves the **last frame up** (a pause, not a
         *   black stop)
         */
        /* Error(message, kind)
         *   it failed. `message` names the control and the clip and says why;
         *   `kind` is one of `NotFound`, `NotAuthorized`, `Unreachable`,
         *   `Decode`, `Error` — a password to ask for and a camera to retry
         *   are not the same answer
         */
        BTA_CLASS_ENUM_PROBE("Video", "Control", build_video, video_props,
                             false, video_options, video_available,
                             "Ended,Error"),
    };
    bta_register_classes(rows, (int)G_N_ELEMENTS(rows));
}
#endif /* MEDIA_VIDEO */

/* ------------------------------------------------------------ AudioPlayer */

static BtaMedia *audio_this(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = JS_GetOpaque(this_val, audioplayer_class_id);

    if (!m) {
        JS_ThrowTypeError(ctx, "not an AudioPlayer");
        return NULL;
    }
    if (m->dead) {
        JS_ThrowPlainError(ctx, "AudioPlayer: torn down");
        return NULL;
    }
    return m;
}

static void audioplayer_finalizer(JSRuntime *rt, JSValue v)
{
    BtaMedia *m = JS_GetOpaque(v, audioplayer_class_id);

    if (!m)
        return;
    /* The runtime is what a finalizer is handed -- no context kept beside it. */
    media_teardown(m);
    /* `self` points at the object being finalised: if we are here, whatever
     * held it is already gone, so there is nothing to release -- and
     * releasing it would be a second free of this very object. */
    m->self = JS_UNDEFINED;
    JS_FreeValueRT(rt, m->on_ended);
    JS_FreeValueRT(rt, m->on_error);
    media_free(m);
}

/* The handlers are strong references in the opaque slot, so the collector is
 * told: a player whose OnEnded closes over the player itself is the exact
 * cycle the Http client taught us about. `self` is not reported here, and
 * says why where it is taken. */
static void audioplayer_gc_mark(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    BtaMedia *m = JS_GetOpaque(v, audioplayer_class_id);

    if (m) {
        JS_MarkValue(rt, m->on_ended, mark);
        JS_MarkValue(rt, m->on_error, mark);
    }
}

static const JSClassDef audioplayer_class = {
    "AudioPlayer",
    .finalizer = audioplayer_finalizer,
    .gc_mark   = audioplayer_gc_mark,
};

static JSValue audio_get_onended(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = audio_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_DupValue(ctx, m->on_ended);
}

static JSValue audio_get_onerror(JSContext *ctx, JSValueConst this_val)
{
    BtaMedia *m = audio_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return JS_DupValue(ctx, m->on_error);
}

/* A handler is a function or nothing: anything else is refused where it is
 * assigned rather than silently never called. */
static JSValue audio_set_handler(JSContext *ctx, JSValueConst val,
                                 const char *name, JSValue *slot)
{
    if (JS_IsUndefined(val) || JS_IsNull(val)) {
        JS_FreeValue(ctx, *slot);
        *slot = JS_UNDEFINED;
        return JS_UNDEFINED;
    }
    if (!JS_IsFunction(ctx, val))
        return JS_ThrowTypeError(ctx, "%s must be a function", name);
    JS_FreeValue(ctx, *slot);
    *slot = JS_DupValue(ctx, val);
    return JS_UNDEFINED;
}

static JSValue audio_set_onended(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaMedia *m = audio_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return audio_set_handler(ctx, val, "OnEnded", &m->on_ended);
}

static JSValue audio_set_onerror(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaMedia *m = audio_this(ctx, this_val);

    if (!m)
        return JS_EXCEPTION;
    return audio_set_handler(ctx, val, "OnError", &m->on_error);
}

static JSValue audioplayer_construct(JSContext *ctx, JSValueConst new_target,
                                     int argc, JSValueConst *argv)
{
    JSValue   proto, obj;
    BtaMedia *m;

    (void)new_target; (void)argv;
    if (argc > 0)
        return JS_ThrowTypeError(ctx, "AudioPlayer takes no arguments");
#ifndef BTA_HAVE_GST
    /* Nothing declarative depends on this one -- no .form builds a player --
     * so the refusal lands at the constructor, where sqlite's does. */
    return media_refuse(ctx);
#endif
    proto = JS_GetClassProto(ctx, audioplayer_class_id);
    obj = JS_NewObjectProtoClass(ctx, proto, audioplayer_class_id);
    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj))
        return obj;
    m = media_new(ctx, false);
    JS_SetOpaque(obj, m);
    return obj;
}

/* --------------------------------------------------------- the three types
 *
 * No global constructor holds these: `Media.Element` makes the first, and the
 * rest arrive from verbs (`Pad`, `Bus`) and signal arguments; a `Device`
 * comes from `Media.Devices`. The
 * descriptions here are the published ones -- `Widget.Members("Element")` and
 * the documentation repositories answer from these tables.
 */

/* type Element */
static const JSCFunctionListEntry element_props[] = {
    /* Add(child) -> Element
     *   puts a child into this bin or pipeline and answers the child, so a
     *   call chains into its own configuration. A child added to a running
     *   pipeline follows it into its state -- the one thing `gst_bin_add`
     *   leaves to the caller -- and adding **unlinks the child's pads**,
     *   which is why `Add` comes before `Link`
     */
    JS_CFUNC_DEF("Add", 1, elem_add),
    /* Link(other, [from], [to]) -> Element
     *   links this element to `other` and answers `other`, so a chain walks a
     *   graph: `src.Link(conv).Link(sink)`. With pad names, that pad on each
     *   side; without, whatever pads meet. Both must already be in one
     *   pipeline, and an element whose pads appear during playback
     *   (`rtspsrc`, `decodebin`) is linked from `On("pad-added")` instead.
     *   A `tee` needs a `queue` per branch or nothing ever finishes -- that
     *   is GStreamer's rule, said here because every graph meets it once
     */
    JS_CFUNC_DEF("Link", 3, elem_link),
    /* Pad(name) -> Pad or null
     *   the named pad if it exists *now* -- `src`, `sink`, or a dynamic name
     *   like `stream_0` once it has appeared -- and `null` when it does not.
     *   What will appear is announced by `On("pad-added")`
     */
    JS_CFUNC_DEF("Pad", 1, elem_pad),
    /* Set(name, value)
     *   an element's property, by the name `gst-inspect-1.0` prints.
     *   Booleans, numbers, strings, an enum's nick, flag names joined by `+`,
     *   `n/d` fractions and caps text are carried; anything else refuses with
     *   a sentence naming the property and what it takes, where gst-launch's
     *   own setter answers nothing at all
     */
    JS_CFUNC_DEF("Set", 2, elem_set),
    /* Get(name) -> number, string or boolean
     *   the property in the spellings `Set` takes -- built from the class and
     *   not from GStreamer's serialised form, so caps answer as
     *   `video/x-raw, format=(string)RGB` and flags as `tcp+udp`. A property
     *   that holds an object refuses: this surface carries no such value
     */
    JS_CFUNC_DEF("Get", 1, elem_get),
    /* Eos()
     *   asks the graph to finish: the end-of-stream event reaches every sink,
     *   writers flush and close their file, and the bus answers `eos` when it
     *   is done. A recorder stops with this and not with `"Null"` -- without
     *   it a muxer's header keeps its placeholder sizes (measured on wavenc)
     */
    JS_CFUNC_DEF("Eos", 0, elem_eos),
    /* Seek(seconds)
     *   moves the graph to that time, **exactly**: what was on its way is
     *   flushed, and the next buffer every sink gets is the one at
     *   `seconds`, not the keyframe before it -- which costs decoding from
     *   that keyframe, and is what a thumbnail at 10 s needs. Asked of the
     *   pipeline once it is `"Paused"` or `"Playing"` (the bus's
     *   `async-done` says a paused one is ready); a paused pipeline
     *   prerolls again at the new time and answers another `async-done`.
     *   Refused for a time that is negative, for a graph this element was
     *   not asked to make Paused or Playing, and for one that cannot seek --
     *   a live source, or a muxer between the source and the sinks, which
     *   has written its header by then: a seek is for a graph that ends in
     *   what it shows, a thumbnail or a player of its own
     */
    JS_CFUNC_DEF("Seek", 1, elem_seek),
    /* On(signal, handler) -> Element
     *   subscribes to a GObject signal, named as `gst-inspect-1.0` prints it
     *   (`pad-added`, `source-setup`); the handler is called with the
     *   signal's arguments after the emitter, and `null` takes it off. A
     *   signal that answers a value is refused, and the handler never runs
     *   inside the GStreamer callback: it is delivered on the main loop, with
     *   a reference on every element or pad it names. The subscription keeps
     *   the element for as long as its pipeline is kept -- playing, or held
     *   by the program -- and goes with it
     */
    JS_CFUNC_DEF("On", 2, elem_on),
    /* Bus -> Bus or null
     *   the bus of the pipeline this element is in -- a child answers its
     *   pipeline's, not the internal one `gst_element_get_bus` would -- and
     *   `null` for an element in no pipeline
     */
    JS_CGETSET_DEF("Bus", elem_get_bus, NULL),
    /* State -> string
     *   which state was asked for: `"Null"`, `"Ready"`, `"Paused"` or
     *   `"Playing"` (any spelling on the way in). **The last asked, not what
     *   a query would answer** (the `Video.Playing` rule); what the pipeline
     *   actually did is read off the bus -- `state-changed`, `async-done`
     */
    JS_CGETSET_DEF("State", elem_get_state, elem_set_state),
    /* Duration -> number
     *   how long the stream is, in seconds, asked of the graph now: `-1`
     *   while it cannot say -- before the preroll, a live source, an MP3
     *   whose length is only known once it is read. Read-only
     */
    JS_CGETSET_DEF("Duration", elem_get_duration, NULL),
    /* Position -> number
     *   where the stream is, in seconds, asked of the graph now -- a
     *   progress bar's value beside `Duration`. `-1` while it cannot say.
     *   Read-only
     */
    JS_CGETSET_DEF("Position", elem_get_position, NULL),
};

/* type Pad */
static const JSCFunctionListEntry pad_props[] = {
    /* Name -> string
     *   the pad's name: `src`, `sink`, or `stream_0` once it has appeared
     */
    JS_CGETSET_DEF("Name", pad_get_name, NULL),
    /* Caps -> string
     *   the caps this pad can take, as text (`video/x-raw, format=(string)RGB`),
     *   or `""` when there are none. What is *flowing* is a different
     *   question, and is not carried yet
     */
    JS_CGETSET_DEF("Caps", pad_get_caps, NULL),
    /* Link(target) -> Pad
     *   links this pad to an `Element` (a compatible pad is found for it, or
     *   requested from a template) or to another `Pad`, and answers the far
     *   pad. A failure says why: not in the same pipeline, both facing the
     *   same way, or formats that do not meet
     */
    JS_CFUNC_DEF("Link", 1, pad_link),
};

/* type Bus */
static const JSCFunctionListEntry bus_props[] = {
    /* On(type, handler) -> Bus
     *   one of ten messages, named as GStreamer spells them: `error`,
     *   `warning` and `info` call `handler(message, kind)` with `kind` one of
     *   `NotFound`, `NotAuthorized`, `Unreachable`, `Decode`, `Error` -- the
     *   players' own words -- `eos`, `clock-lost` and `async-done` call
     *   `handler()`, `buffering` calls `handler(percent)`,
     *   `state-changed` calls `handler(name, state)`, and `element` calls
     *   `handler(name, fields)` for a plugin's own message: the `level`
     *   element posts `rms`, `peak` and `decay` in dB, an array per channel.
     *   `fields` is an object of numbers, strings, booleans and arrays of
     *   numbers; a field carrying anything else is left out. `tag` calls
     *   `handler(name, tags, scope)` when an element finds a file's or a
     *   stream's tags: `tags` by GStreamer's names (`title`, `artist`,
     *   `track-number`), as `Probe.Media`'s `Tags` are -- a picture and
     *   GStreamer's translated descriptions left out -- and `scope`
     *   `"Global"` or `"Stream"`, as the list says of itself. **They arrive
     *   more than once and mostly from a sink**: each element that passes
     *   the tags on may post them, a sink posts them scoped to its stream
     *   (a file's own title included), and a list grows as more is found --
     *   keep the last value of each name. `null` takes it
     *   off. Handlers run on the main loop, and live as long as the pipeline
     *   does: while it plays, or while the program holds it
     */
    JS_CFUNC_DEF("On", 2, bus_on),
};

/* type Device */
static const JSCFunctionListEntry device_props[] = {
    /* Name -> string
     *   what the desktop calls it: `"Integrated Camera"`, a headset's name
     */
    JS_CGETSET_DEF("Name", device_get_name, NULL),
    /* Class -> string
     *   GStreamer's class: `"Video/Source"` for a camera, `"Audio/Source"`
     *   for a microphone, `"Audio/Sink"` for a speaker
     */
    JS_CGETSET_DEF("Class", device_get_class, NULL),
    /* Modes -> array
     *   what it can produce, one object per format GStreamer reports:
     *   `Type` (`"video/x-raw"`, `"image/jpeg"`, `"audio/x-raw"`), the
     *   fields under their GStreamer names (`width`, `height`, `format`,
     *   `rate`, `channels`; a rate as a number, `30` or `7.5`; a list as an
     *   array, a range left out), and `Caps`, the same mode as text for a
     *   `capsfilter`. A camera usually lists one per size; a device that
     *   reports nothing answers `[]`
     */
    JS_CGETSET_DEF("Modes", device_get_modes, NULL),
    /* Properties -> object
     *   what its provider says about it (`device.path`, `device.api`,
     *   `is-default` ...), numbers, strings and booleans. Provider- and
     *   platform-specific: for showing or logging, not for choosing
     */
    JS_CGETSET_DEF("Properties", device_get_properties, NULL),
    /* Element() -> Element
     *   a new source (or sink) element already pointed at this device --
     *   `pipewiresrc`, `v4l2src`, `mfvideosrc`, `wasapi2src`, whichever the
     *   platform's provider makes -- to `Add` to a pipeline like any other.
     *   Each call makes another one
     */
    JS_CFUNC_DEF("Element", 0, device_element),
};

static void element_finalizer(JSRuntime *rt, JSValue v)
{
    BtaElem *e = JS_GetOpaque(v, element_class_id);

    if (!e)
        return;
    /* Its own claim points at this very object: forgotten, not freed. The
     * claims it holds -- a pipeline's Buses and children -- go first, so a
     * child is finalised (its subscriptions with it) before the pipeline is
     * taken to Null under it. */
    media_claim_forget(&e->sub_claim);
    media_claims_release(rt, e);
    if (e->signals) {
        GHashTableIter it;
        gpointer key, val;

        g_hash_table_iter_init(&it, e->signals);
        while (g_hash_table_iter_next(&it, &key, &val)) {
            ElemSub *sub = val;

            JS_FreeValueRT(rt, sub->handler);
            sub->handler = JS_UNDEFINED;
        }
    }
    elem_teardown(e);
    /* `self` points at the object being finalised: whatever held it is gone
     * already, and releasing it would be a second free of this very object. */
    e->self = JS_UNDEFINED;
    g_free(e);
}

/* The handlers are strong references in the opaque slot, so the collector is
 * told -- the audioplayer's rule, one table over -- and so are the claims a
 * pipeline's wrapper holds, which is what makes them collectable with it. */
static void element_gc_mark(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    BtaElem *e = JS_GetOpaque(v, element_class_id);
    GHashTableIter it;
    gpointer key, val;

    if (!e)
        return;
    for (GList *l = e->claims; l; l = l->next)
        JS_MarkValue(rt, ((MediaClaim *)l->data)->value, mark);
    if (!e->signals)
        return;
    g_hash_table_iter_init(&it, e->signals);
    while (g_hash_table_iter_next(&it, &key, &val)) {
        ElemSub *sub = val;

        JS_MarkValue(rt, sub->handler, mark);
    }
}

static const JSClassDef element_class = {
    "Element",
    .finalizer = element_finalizer,
    .gc_mark   = element_gc_mark,
};

static void pad_finalizer(JSRuntime *rt, JSValue v)
{
    BtaPad *p = JS_GetOpaque(v, pad_class_id);

    (void)rt;
    if (!p)
        return;
    pad_teardown(p);
    g_free(p);
}

static const JSClassDef pad_class = {
    "Pad",
    .finalizer = pad_finalizer,
};

static void bus_finalizer(JSRuntime *rt, JSValue v)
{
    BtaBus *b = JS_GetOpaque(v, bus_class_id);

    if (!b)
        return;
    for (int i = 0; i < (int)G_N_ELEMENTS(MEDIA_BUS_TYPES); i++) {
        JS_FreeValueRT(rt, b->handlers[i]);
        b->handlers[i] = JS_UNDEFINED;
    }
    media_claim_forget(&b->claim);   /* it points at this very object */
    bus_teardown(b);
    g_free(b);
}

static void bus_gc_mark(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    BtaBus *b = JS_GetOpaque(v, bus_class_id);

    if (!b)
        return;
    for (int i = 0; i < (int)G_N_ELEMENTS(MEDIA_BUS_TYPES); i++)
        JS_MarkValue(rt, b->handlers[i], mark);
}

static const JSClassDef bus_class = {
    "Bus",
    .finalizer = bus_finalizer,
    .gc_mark   = bus_gc_mark,
};

static void device_finalizer(JSRuntime *rt, JSValue v)
{
    BtaDevice *d = JS_GetOpaque(v, device_class_id);

    (void)rt;
    if (!d)
        return;
#ifdef BTA_HAVE_GST
    if (d->device)
        gst_object_unref(d->device);
#endif
    g_free(d);
}

static const JSClassDef device_class = {
    "Device",
    .finalizer = device_finalizer,
};

static const JSCFunctionListEntry media_global_props[] = {
    /* Element(type, [props]) -> Element
     *   builds an element by its factory name (`rtspsrc`, `tee`, `wavenc`)
     *   and applies `props` through `Set`, property by property -- except
     *   one `gst-inspect-1.0` says can be set only at construction, which
     *   goes into the construction itself, the one place it is taken. A
     *   name this installation has no type for refuses instead of building
     *   nothing
     */
    JS_CFUNC_DEF("Element", 2, media_element),
    /* Devices([class]) -> Device[]
     *   the cameras, microphones and speakers the desktop knows of now, each
     *   once: no argument answers those three kinds, and a class keeps to
     *   one -- `"Video/Source"`, `"Audio/Source"`, `"Audio/Sink"`, or another
     *   of GStreamer's. Each answers `Name`,
     *   `Modes` and `Element()`, a source already pointed at it, so a camera
     *   is chosen by name on every platform GStreamer has a provider for
     *   (PipeWire or V4L2, Media Foundation, AVFoundation). It asks the
     *   system every time, tens of milliseconds, a couple of hundred for
     *   all three: ask on a button, not on a timer
     */
    JS_CFUNC_DEF("Devices", 1, media_devices),
};

/* `Probe.Media`: the media part's verb on the runtime's `Probe`, which
 * bta_probe.c owns -- added to the object that is there, or to one made here
 * that bta_probe.c then adds to, since the host decides which runs first. In
 * the core `Probe` is the check's stand-in, and the touch of `Probe.Media` is
 * what installs this part (bta_headless.c). */
static const JSCFunctionListEntry probe_media_props[] = {
    /* Media(path) -> { Duration, Seekable, Bitrate, Container, Title, Artist, Album, Cover, CoverType, Audio, Video, Tags }
     *   what an audio or video file is, without playing it: `Duration` in
     *   seconds (`-1` when it cannot say), `Seekable`, `Bitrate` in bits per
     *   second (the file's declared one, else its size over its length),
     *   `Container` (`"Ogg"`, `"Matroska"`, `"MP4"`, `null` for a bare
     *   stream such as FLAC or MP3), and `Title`, `Artist`, `Album` (`""`
     *   when it has none). `Cover` is the picture it carries -- its front
     *   cover when it says which -- as `Bytes`, for
     *   `Bitmap.FromBytes(info.Cover)`, and `CoverType` its MIME type
     *   (`"image/jpeg"`); `null` and `""` for none. `Audio` is one `{ Codec, Channels, Rate, Caps }`
     *   per sound stream, `Video` one `{ Codec, Width, Height, Rate, Caps }`
     *   per picture stream -- `Codec` a name (`"FLAC"`, `"MP3"`, `"H.264"`),
     *   `Caps` GStreamer's whole description -- and `Tags` every tag the file
     *   carries, by GStreamer's name (`"track-number"`, `"genre"`), the cover
     *   picture left out. `null` when `path` is not there or not a file this
     *   machine's GStreamer can read. Nothing is decoded: the streams are
     *   parsed up to their first frame, tens of milliseconds for a local
     *   file. Both hosts, a `main` included; where the media part is not
     *   installed it says so
     */
    JS_CFUNC_DEF("Media", 1, probe_media),
};

static void media_probe_install(JSContext *ctx, JSValue global)
{
    JSValue probe = JS_GetPropertyStr(ctx, global, "Probe");

    if (!JS_IsObject(probe)) {
        JS_FreeValue(ctx, probe);
        probe = JS_NewObject(ctx);
    }
    JS_SetPropertyFunctionList(ctx, probe, probe_media_props,
                               G_N_ELEMENTS(probe_media_props));
    JS_SetPropertyStr(ctx, global, "Probe", probe);
}

static bool media_init(JSContext *ctx, JSValue global)
{
#ifdef BTA_HAVE_GST
    media_main_thread = g_thread_self();
#endif
    JS_NewClassID(JS_GetRuntime(ctx), &audioplayer_class_id);
    JS_NewClass(JS_GetRuntime(ctx), audioplayer_class_id, &audioplayer_class);

    JSValue proto = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, proto, audioplayer_props,
                               G_N_ELEMENTS(audioplayer_props));
    JS_SetClassProto(ctx, audioplayer_class_id, proto);

    JSValue ctor = JS_NewCFunction2(ctx, audioplayer_construct, "AudioPlayer", 0,
                                    JS_CFUNC_constructor, 0);

    JS_SetPropertyStr(ctx, global, "AudioPlayer", ctor);

    /* The elements API: four classes no global holds, and the `Media` object
     * that makes the first of them (`Media.Devices` the fourth). Registered in both builds -- the classes
     * answer about themselves with no engine, the designer's rule. */
    JS_NewClassID(JS_GetRuntime(ctx), &element_class_id);
    JS_NewClass(JS_GetRuntime(ctx), element_class_id, &element_class);
    JS_NewClassID(JS_GetRuntime(ctx), &pad_class_id);
    JS_NewClass(JS_GetRuntime(ctx), pad_class_id, &pad_class);
    JS_NewClassID(JS_GetRuntime(ctx), &bus_class_id);
    JS_NewClass(JS_GetRuntime(ctx), bus_class_id, &bus_class);

    JSValue element_proto = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, element_proto, element_props,
                               G_N_ELEMENTS(element_props));
    JS_SetClassProto(ctx, element_class_id, element_proto);

    JSValue pad_proto = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, pad_proto, pad_props, G_N_ELEMENTS(pad_props));
    JS_SetClassProto(ctx, pad_class_id, pad_proto);

    JSValue bus_proto = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, bus_proto, bus_props, G_N_ELEMENTS(bus_props));
    JS_SetClassProto(ctx, bus_class_id, bus_proto);

    JS_NewClassID(JS_GetRuntime(ctx), &device_class_id);
    JS_NewClass(JS_GetRuntime(ctx), device_class_id, &device_class);

    JSValue device_proto = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, device_proto, device_props,
                               G_N_ELEMENTS(device_props));
    JS_SetClassProto(ctx, device_class_id, device_proto);

    JSValue media = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, media, media_global_props,
                               G_N_ELEMENTS(media_global_props));
#ifdef BTA_HAVE_GST
    /* Available
     *   whether this build has GStreamer, and so whether `Element` can build
     *   anything. It says nothing about whether a *specific* element exists
     *   on the machine: that question is refused per name
     */
    JS_SetPropertyStr(ctx, media, "Available", JS_NewBool(ctx, true));
#else
    /* Available
     *   whether this build has GStreamer, and so whether `Element` can build
     *   anything. It says nothing about whether a *specific* element exists
     *   on the machine: that question is refused per name
     */
    JS_SetPropertyStr(ctx, media, "Available", JS_NewBool(ctx, false));
#endif
    JS_SetPropertyStr(ctx, global, "Media", media);
    media_probe_install(ctx, global);
    return true;
}

static guint media_pending(void)
{
    guint n = 0;

    /* A player playing is owed an answer -- an EOS or an error -- the way a
     * running child is. A paused one is a deliberate hold, not work in
     * flight, so it keeps no console project alive. The elements half is the
     * same rule (a pipeline asked Playing), plus the signal deliveries still
     * on their way: the loop must not end between an emission and its
     * handler. */
    for (GList *l = media_live; l; l = l->next) {
        BtaMedia *m = l->data;

        if (!m->dead && m->wants)
            n++;
    }
    for (GList *l = elements_live; l; l = l->next) {
        BtaElem *e = l->data;

        if (!e->dead && e->hold_play)
            n++;
    }
    g_mutex_lock(&media_sig_mutex);
    n += g_list_length(media_calls);
    g_mutex_unlock(&media_sig_mutex);
    return n;
}

/*
 * Stop every engine, then let go of every keepalive -- in that order, and
 * both here rather than in media_teardown.
 *
 * The keepalive a playing player holds on its own JS object is a reference
 * nothing else will ever release, and quickjs asserts that no object is left
 * alive when the runtime goes (`list_empty(&rt->gc_obj_list)` in
 * JS_FreeRuntime) -- so a program that ended with a cue still playing aborted
 * there. It cannot be released inside the walk either: dropping the last
 * reference runs the finalizer, which frees the very struct the walk is
 * holding. So the references are taken away first, the engines stopped
 * second, and the values freed last, when media_live is already empty and
 * nothing will touch a BtaMedia again.
 *
 * The containers themselves stay with their owners (the GtkPicture's qdata,
 * the JS finalizer), which is the Http mold: cleanup cancels what is
 * external, finalizers free what is held.
 */
static void media_cleanup(void)
{
    struct Held { JSContext *ctx; JSValue value; };
    GArray *held = g_array_new(FALSE, FALSE, sizeof(struct Held));

    for (GList *l = media_live; l; l = l->next) {
        BtaMedia *m = l->data;

        if (!JS_IsUndefined(m->self) && m->ctx) {
            struct Held h = { m->ctx, m->self };

            m->self = JS_UNDEFINED;
            g_array_append_val(held, h);
        }
    }
    /* The same walk for the elements half, and for the buses: every strong
     * JSValue a C struct holds is taken away first, the engines are stopped
     * second, and the values freed last -- the note above, three times. The
     * deliveries on their way hold no JSValue at all, only C and references:
     * they are dropped after the teardowns, which empty the watch registry
     * they share. */
    for (GList *l = elements_live; l; l = l->next) {
        BtaElem *e = l->data;

        if (!JS_IsUndefined(e->self) && e->ctx) {
            struct Held h = { e->ctx, e->self };

            e->self = JS_UNDEFINED;
            g_array_append_val(held, h);
        }
        if (e->sub_claim) {
            struct Held h = { NULL, JS_UNDEFINED };

            h.value = media_claim_take(&e->sub_claim, &h.ctx);
            g_array_append_val(held, h);
        }
        if (e->signals) {
            GHashTableIter it;
            gpointer key, val;

            g_hash_table_iter_init(&it, e->signals);
            while (g_hash_table_iter_next(&it, &key, &val)) {
                ElemSub *sub = val;

                if (!JS_IsUndefined(sub->handler) && e->ctx) {
                    struct Held h = { e->ctx, sub->handler };

                    sub->handler = JS_UNDEFINED;
                    g_array_append_val(held, h);
                }
            }
        }
    }
    for (GList *l = buses_live; l; l = l->next) {
        BtaBus *b = l->data;

        if (b->claim) {
            struct Held h = { NULL, JS_UNDEFINED };

            h.value = media_claim_take(&b->claim, &h.ctx);
            g_array_append_val(held, h);
        }
        for (int i = 0; i < (int)G_N_ELEMENTS(MEDIA_BUS_TYPES); i++) {
            if (!JS_IsUndefined(b->handlers[i]) && b->ctx) {
                struct Held h = { b->ctx, b->handlers[i] };

                b->handlers[i] = JS_UNDEFINED;
                g_array_append_val(held, h);
            }
        }
    }
    while (media_live)
        media_teardown(media_live->data);
    while (elements_live)
        elem_teardown(elements_live->data);
    while (buses_live)
        bus_teardown(buses_live->data);
    media_calls_cleanup();
    for (guint i = 0; i < held->len; i++) {
        struct Held *h = &g_array_index(held, struct Held, i);

        JS_FreeValue(h->ctx, h->value);
    }
    g_array_free(held, TRUE);
}

/* ================================================================== the part
 *
 * What this build of the file is to the host that has it (see the head of
 * the file). The core's part has no widget row: its `Video` is the core's
 * stand-in, which a console program cannot build anyway.
 */
static const BtaPart media_part = {
    .abi              = BTA_PART_ABI,
    .name             = "media",
#ifdef BTA_HEADLESS
    .host             = "core",
#else
    .host             = "gui",
#endif
    .version          = BTA_VERSION_STRING,
#ifdef MEDIA_VIDEO
    .register_classes = media_register,
#endif
    .init             = media_init,
    .cleanup          = media_cleanup,
    .pending          = media_pending,
};

#ifdef BTA_PART_MODULE
G_MODULE_EXPORT const BtaPart *bta_part_entry(void);

G_MODULE_EXPORT const BtaPart *bta_part_entry(void)
{
    return &media_part;
}
#else
const BtaPart *bta_media_builtin(void)
{
    return &media_part;
}

/* The graphical host's choice, made once while its class table is assembled:
 * the part when this build made one and it opens, else this file's own
 * refusing half -- the classes exist either way, which is the designer's
 * rule (a .form naming a Video loads where nothing can play it). The metadata
 * host never opens anything: its rows are the same in both. */
const BtaPart *bta_media_part(void)
{
#if defined(BTA_MEDIA_PART) && !defined(BTA_META_ONLY)
    const BtaPart *part = bta_part_open("media");

    if (part)
        return part;
#endif
    return &media_part;
}
#endif

#ifdef BTA_HAVE_GST

/* ================================================================= engine
 *
 * playbin3 plus, for a Video, the gtk4paintablesink whose paintable the
 * GtkPicture shows. Everything above this line is spelling; everything below
 * it is GStreamer.
 */

static double media_seconds(gint64 ns)
{
    return (double)ns / (double)GST_SECOND;
}

/* The credentials reach the source here, on whatever source the playbin built
 * for this URI. Asked by property rather than by type: only rtspsrc answers
 * today, and the next source with an identity of its own is configured rather
 * than ignored. user-id/user-pw are what digest auth challenges against.
 *
 * This is not necessarily the main thread -- a source is built on whatever
 * thread carries the state change, and rebuilt on a redirect -- which is why
 * the strings are read under the lock the setters write under. */
static void media_source_setup(GstElement *playbin, GstElement *src, gpointer data)
{
    BtaMedia     *m     = data;
    GObjectClass *klass = G_OBJECT_GET_CLASS(src);

    (void)playbin;
    if (!m || m->dead)
        return;
    g_mutex_lock(&m->creds);
    if (m->user && g_object_class_find_property(klass, "user-id"))
        g_object_set(src, "user-id", m->user, NULL);
    if (m->pass && g_object_class_find_property(klass, "user-pw"))
        g_object_set(src, "user-pw", m->pass, NULL);
    g_mutex_unlock(&m->creds);
    if (g_object_class_find_property(klass, "latency"))
        g_object_set(src, "latency", (guint)MAX(m->latency, 0), NULL);
}

#ifdef MEDIA_VIDEO
static BtaWidget *media_widget(BtaMedia *m)
{
    /* Resolved now and not kept: the wrapper may be gone while its Gtk still
     * plays (Remove drops the parent's reference), and a BtaWidget read after
     * its finalizer cleared the quark is freed memory. No wrapper, no
     * subscriber: the frames go on, the event does not. */
    if (!m->picture)
        return NULL;
    return g_object_get_data(G_OBJECT(m->picture), BTA_WIDGET_QUARK);
}
#endif

/* A handler runs with the player's own reference held (media_hold_self), so
 * nothing it does can free the struct underneath -- but the context is read
 * into a local anyway, because that was the crash: an OnEnded that dropped
 * the last reference left `m` freed and the next line read `m->ctx`. The
 * handler itself is duplicated for the length of the call, since assigning
 * OnEnded from inside OnEnded would otherwise free the function running. */
static void media_call(BtaMedia *m, JSValue fn, int argc, JSValueConst *argv)
{
    JSContext *ctx = m->ctx;

    if (m->dead || !ctx || !JS_IsFunction(ctx, fn))
        return;

    JSValue held = JS_DupValue(ctx, fn);
    JSValue r    = JS_Call(ctx, held, JS_UNDEFINED, argc, argv);

    if (JS_IsException(r))
        bta_dump_error(ctx);
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, held);
    bta_drain_jobs(JS_GetRuntime(ctx));
}

/* Ended and Error are emitted with their names spelled out, in both
 * spellings, so tests/api/Check.js can see them: an event dispatched through
 * a variable is an event whose arity nothing checks -- and this one grew an
 * argument. A Video exists only where there is a toolkit (MEDIA_VIDEO). */
static void media_fire_ended(BtaMedia *m)
{
#ifdef MEDIA_VIDEO
    if (m->is_video) {
        BtaWidget *w = media_widget(m);

        if (w)
            bta_emit(w, "Ended", 0, NULL);
        return;
    }
#endif
    media_call(m, m->on_ended, 0, NULL);
}

static void media_fire_error(BtaMedia *m, const char *message, const char *kind)
{
    JSContext *ctx = m->ctx;

    if (!ctx)
        return;

    JSValue args[2] = { JS_NewString(ctx, message), JS_NewString(ctx, kind) };

#ifdef MEDIA_VIDEO
    if (m->is_video) {
        BtaWidget *w = media_widget(m);

        if (w)
            bta_emit(w, "Error", 2, (JSValueConst *)args);
    } else
#endif
    {
        media_call(m, m->on_error, 2, (JSValueConst *)args);
    }
    JS_FreeValue(ctx, args[0]);
    JS_FreeValue(ctx, args[1]);
}

static void media_on_eos(BtaMedia *m)
{
    m->at_end = true;
    if (m->loop && m->playbin &&
        gst_element_seek_simple(m->playbin, GST_FORMAT_TIME,
                                GST_SEEK_FLAG_FLUSH, 0)) {
        m->at_end = false;
        return;
    }
    /* The last frame stays up: PAUSED, not NULL. */
    if (m->playbin)
        gst_element_set_state(m->playbin, GST_STATE_PAUSED);
    m->wants = false;

    /*
     * **A Video's `m` is not held across the event.** It belongs to the
     * picture's qdata, and a handler that takes the control out and drops it
     * (`Vid_Ended() { this.Vid.Remove(); this.Vid = undefined; }`) finalises
     * the widget, the qdata and `m` inside the emit -- so reading `m->self`
     * afterwards was a heap-use-after-free, measured under build-asan. A Video
     * has no `self` to drop anyway: the answer is read before the event.
     */
    bool video = m->is_video;
    media_fire_ended(m);
    if (!video)
        media_drop_self(m);   /* the last line: it may finalise m */
}

/* What kind of failure it was, in the Http client's vocabulary and for the
 * same reason: a form has to be able to tell a camera that refused the
 * password from one that is not answering at all, without reading the prose
 * back -- and the prose is GStreamer's, in the user's language. */
static const char *media_kind_for(const GError *err)
{
    if (!err)
        return "Error";
    if (err->domain == GST_RESOURCE_ERROR) {
        switch (err->code) {
        case GST_RESOURCE_ERROR_NOT_FOUND:
            return "NotFound";
        case GST_RESOURCE_ERROR_NOT_AUTHORIZED:
            return "NotAuthorized";
        case GST_RESOURCE_ERROR_OPEN_READ:
        case GST_RESOURCE_ERROR_OPEN_READ_WRITE:
        case GST_RESOURCE_ERROR_READ:
        case GST_RESOURCE_ERROR_BUSY:
            return "Unreachable";
        default:
            return "Error";
        }
    }
    if (err->domain == GST_STREAM_ERROR) {
        switch (err->code) {
        case GST_STREAM_ERROR_TYPE_NOT_FOUND:
        case GST_STREAM_ERROR_CODEC_NOT_FOUND:
        case GST_STREAM_ERROR_WRONG_TYPE:
        case GST_STREAM_ERROR_DECODE:
        case GST_STREAM_ERROR_DEMUX:
            return "Decode";
        default:
            return "Error";
        }
    }
    return "Error";
}

/*
 * What went wrong, in words of ours.
 *
 * **GStreamer's messages are translated like any other gettext user's** --
 * "Recurso no encontrado." on a Spanish desktop, "Resource not found." on an
 * English one (measured) -- so the domain and the code are read here, as the
 * kind already is.  A pair this table does not know falls to
 * `bta_gerror_text`, which names the domain and the code rather than quoting
 * a sentence that moves with the desktop.
 */
static const char *media_error_text(const GError *err)
{
    if (err && err->domain == GST_RESOURCE_ERROR) {
        switch (err->code) {
        case GST_RESOURCE_ERROR_NOT_FOUND:       return "the resource was not found";
        case GST_RESOURCE_ERROR_BUSY:            return "the resource is busy";
        case GST_RESOURCE_ERROR_OPEN_READ:
        case GST_RESOURCE_ERROR_OPEN_READ_WRITE: return "it could not be opened for reading";
        case GST_RESOURCE_ERROR_OPEN_WRITE:      return "it could not be opened for writing";
        case GST_RESOURCE_ERROR_CLOSE:           return "it could not be closed";
        case GST_RESOURCE_ERROR_READ:            return "it could not be read";
        case GST_RESOURCE_ERROR_WRITE:           return "it could not be written";
        case GST_RESOURCE_ERROR_SEEK:            return "it cannot seek there";
        case GST_RESOURCE_ERROR_SYNC:            return "it could not be synchronized";
        case GST_RESOURCE_ERROR_SETTINGS:        return "its settings were refused";
        case GST_RESOURCE_ERROR_NO_SPACE_LEFT:   return "no space left";
        case GST_RESOURCE_ERROR_NOT_AUTHORIZED:  return "it is not authorized";
        default: break;
        }
    } else if (err && err->domain == GST_STREAM_ERROR) {
        switch (err->code) {
        case GST_STREAM_ERROR_TYPE_NOT_FOUND:    return "its type does not say how to read it";
        case GST_STREAM_ERROR_WRONG_TYPE:        return "it is not the type its name says";
        case GST_STREAM_ERROR_CODEC_NOT_FOUND:   return "no decoder is installed for it";
        case GST_STREAM_ERROR_DECODE:            return "it could not be decoded";
        case GST_STREAM_ERROR_ENCODE:            return "it could not be encoded";
        case GST_STREAM_ERROR_DEMUX:             return "it could not be separated into streams";
        case GST_STREAM_ERROR_MUX:               return "it could not be put into one stream";
        case GST_STREAM_ERROR_FORMAT:            return "the format is not usable here";
        case GST_STREAM_ERROR_DECRYPT:           return "it could not be decrypted";
        case GST_STREAM_ERROR_DECRYPT_NOKEY:     return "it needs a key to be decrypted";
        case GST_STREAM_ERROR_NOT_IMPLEMENTED:   return "it is not implemented";
        default: break;
        }
    } else if (err && err->domain == GST_LIBRARY_ERROR) {
        switch (err->code) {
        case GST_LIBRARY_ERROR_INIT:      return "the library would not start";
        case GST_LIBRARY_ERROR_SHUTDOWN:  return "the library would not stop";
        case GST_LIBRARY_ERROR_SETTINGS:  return "the library refused its settings";
        case GST_LIBRARY_ERROR_ENCODE:    return "the library could not encode it";
        default: break;
        }
    }

    return bta_gerror_text(err);
}

/* Whether the error is the audio sink's, which on a machine with no audio
 * endpoint is a reason to lose the sound and not the picture.  The source
 * element is the sink that failed (`audiosink-actual-sink-wasapi2`, and its
 * siblings), and the GError is the resource/settings family. */
static bool media_error_is_audio(GstMessage *msg, const GError *err)
{
    GstObject  *src;
    const char *name;

    if (!err || err->domain != GST_RESOURCE_ERROR)
        return false;
    switch (err->code) {
    case GST_RESOURCE_ERROR_SETTINGS:
    case GST_RESOURCE_ERROR_OPEN_READ:
    case GST_RESOURCE_ERROR_OPEN_READ_WRITE:
        break;
    default:
        return false;
    }
    src = GST_MESSAGE_SRC(msg);
    name = src ? GST_OBJECT_NAME(src) : NULL;
    return name && strstr(name, "audiosink") != NULL;
}

/* No sound on a machine with nowhere to put it: the audio branch off, and a
 * fakesink for whatever asks. Kept by the player, so a pipeline built again is
 * built this way (see engine_park). */
static void engine_mute_branch(BtaMedia *m)
{
    guint       flags = 0;
    GstElement *fsink = gst_element_factory_make("fakesink", NULL);

    g_object_get(m->playbin, "flags", &flags, NULL);
    g_object_set(m->playbin, "flags", flags & ~(guint)0x2, NULL);
    if (fsink)
        g_object_set(m->playbin, "audio-sink", fsink, NULL);
}

/*
 * **The decoder is running before the source is.** uridecodebin3 takes its
 * source to PAUSED and its decodebin3 after it. Data that arrives in between
 * meets pads that are not active yet, which reads as a pipeline being stopped,
 * and the source never sends again: `Playing` true, no picture, no error. A
 * machine with one processor hits it (88 starts of 150, each after a clip
 * stopped while it began); the pipeline is taken to READY first so that no
 * parent is behind its child. The older `playbin` has no such element, and
 * nothing is done.
 */
static void engine_prime_decoder(BtaMedia *m)
{
    GstIterator *it;
    GValue       v = G_VALUE_INIT;

    if (!m->playbin || GST_STATE(m->playbin) >= GST_STATE_PAUSED)
        return;
    gst_element_set_state(m->playbin, GST_STATE_READY);
    it = gst_bin_iterate_all_by_element_factory_name(GST_BIN(m->playbin),
                                                     "decodebin3");
    while (gst_iterator_next(it, &v) == GST_ITERATOR_OK) {
        gst_element_set_state(g_value_get_object(&v), GST_STATE_PAUSED);
        g_value_reset(&v);
    }
    g_value_unset(&v);
    gst_iterator_free(it);
}

/*
 * **The video sink gets ready here, on the main thread, before a pipeline
 * starts.** On its way out of NULL a gtk4paintablesink asks the main thread for
 * its GL context and waits. Left to the playbin that happens on a streaming
 * thread holding the playsink's lock -- and a `Stop`, a new `Uri` or a `Delete`
 * wants that lock from the main thread: each waits for the other, for ever, with
 * the window frozen. Ready already, it has nothing to ask. Whoever takes the
 * pipeline to NULL takes the sink there too, since a playbin stopped before it
 * placed its sink does not know it has one.
 */
static void engine_prime(BtaMedia *m)
{
    GstState now = GST_STATE_NULL;

    if (m->sink) {
        gst_element_get_state(m->sink, &now, NULL, 0);
        if (now < GST_STATE_READY)
            gst_element_set_state(m->sink, GST_STATE_READY);
    }
    engine_prime_decoder(m);
}

static void media_on_error(BtaMedia *m, GstMessage *msg)
{
    GError *err = NULL;
    gchar  *dbg = NULL;

    gst_message_parse_error(msg, &err, &dbg);
    m->at_end = false;
    m->wants  = false;
    if (m->playbin)
        gst_element_set_state(m->playbin, GST_STATE_NULL);

    /* A Video keeps its picture when the machine has no audio endpoint.  The
     * first audio error rebuilds the pipeline with a fakesink and the audio
     * branch off; a second failure is reported, because then it is not the
     * missing device.  An AudioPlayer has nothing left to save and still
     * reports it. */
    if (m->is_video && !m->audio_fallback && media_error_is_audio(msg, err)) {
        m->audio_fallback = true;
        engine_mute_branch(m);
        if (m->uri)
            g_object_set(m->playbin, "uri", m->uri, NULL);
        m->buffering = 100;
        m->wants     = true;
        engine_prime(m);
        gst_element_set_state(m->playbin, GST_STATE_PLAYING);
        bta_log_debug(m->ctx,
                      "no audio device: playing the video without sound");
        g_clear_error(&err);
        g_free(dbg);
        return;
    }

    /* http_error_text's shape, because a message naming neither the player
     * nor what it was playing is a status line nobody can act on. */
    char *text = g_strdup_printf("%s: cannot play '%s': %s", media_who(m),
                                 m->declared ? m->declared : "",
                                 err ? media_error_text(err)
                                     : "playback failed");

    if (dbg)
        bta_log_debug(m->ctx, dbg);

    /* The same as the end above: a Video's handler may free `m`. */
    bool video = m->is_video;
    media_fire_error(m, text, media_kind_for(err));
    g_free(text);
    g_clear_error(&err);
    g_free(dbg);
    if (!video)
        media_drop_self(m);   /* the last line: it may finalise m */
}

/*
 * Buffering, which playbin leaves to whoever owns the pipeline: a stream that
 * has run its queue dry keeps PLAYING and stutters unless it is held at
 * PAUSED until the buffer refills. Not for a live source -- a camera has
 * nothing to catch up on and pausing one only drops frames -- which is what
 * NO_PREROLL told us when the state was set.
 */
static void media_on_buffering(BtaMedia *m, GstMessage *msg)
{
    gint pct = 100;

    gst_message_parse_buffering(msg, &pct);
    m->buffering = CLAMP(pct, 0, 100);
    if (m->live || !m->wants || !m->playbin)
        return;
    gst_element_set_state(m->playbin,
                          pct < 100 ? GST_STATE_PAUSED : GST_STATE_PLAYING);
}

static gboolean media_bus_cb(GstBus *bus, GstMessage *msg, gpointer data)
{
    BtaMedia *m = data;

    (void)bus;
    if (!m || m->dead)
        return TRUE;
    switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_EOS:
        media_on_eos(m);
        break;
    case GST_MESSAGE_ERROR:
        media_on_error(m, msg);
        break;
    case GST_MESSAGE_BUFFERING:
        media_on_buffering(m, msg);
        break;
    case GST_MESSAGE_CLOCK_LOST:
        /* A clock that goes away (an audio device unplugged, a stream
         * reconnected) is picked up again by going through PAUSED. */
        if (m->wants && m->playbin) {
            gst_element_set_state(m->playbin, GST_STATE_PAUSED);
            gst_element_set_state(m->playbin, GST_STATE_PLAYING);
        }
        break;
    case GST_MESSAGE_WARNING: {
        /* Not an Error: playback goes on. It goes to the log because the
         * reason a stream sounds wrong is usually written here. */
        GError *err = NULL;
        gchar  *dbg = NULL;

        gst_message_parse_warning(msg, &err, &dbg);
        if (err) {
            char *line = g_strdup_printf("%s: %s", media_who(m),
                                         media_error_text(err));

            bta_log_debug(m->ctx, line);
            g_free(line);
        }
        g_clear_error(&err);
        g_free(dbg);
        break;
    }
    default:
        break;
    }
    return TRUE;
}

/* After `Attach` the picture shows the program's sink, so a `Play` from the
 * Video's own `Uri` puts its own sink's paintable back first -- the picture
 * is the one place both write, and only one of them may own it. The core's
 * part has no picture, and nothing to reclaim. */
static void video_reclaim(BtaMedia *m)
{
#ifdef MEDIA_VIDEO
    GstElement   *sink = NULL;
    GdkPaintable *p    = NULL;

    if (!m->attached || !m->playbin)
        return;
    g_object_get(m->playbin, "video-sink", &sink, NULL);
    if (sink) {
        g_object_get(sink, "paintable", &p, NULL);
        gst_object_unref(sink);
    }
    gtk_picture_set_paintable(GTK_PICTURE(m->picture), p);
    if (p)
        g_object_unref(p);
    m->attached = false;
#else
    (void)m;
#endif
}

/* The pipeline is built on first use, so constructing a Video never fails for
 * lack of a plugin: Widget.New("Video") and CssNode() work regardless, and
 * the refusal lands where playback was asked for, naming the element.
 *
 * gst_init is here and not in media_init for the same reason: it reads
 * the plugin registry, which costs 6 ms with the cache warm and 573 ms
 * without it (measured) -- a bill every program in the tree used to pay, the
 * IDE included, for a feature most of them never touch. */
static bool engine_ensure(JSContext *ctx, BtaMedia *m)
{
    static bool gst_ready = false;
    GstElement *pb;
    GstBus     *bus;

    if (m->playbin) {
        video_reclaim(m);
        return true;
    }
    if (!gst_ready) {
        gst_init(NULL, NULL);
        gst_ready = true;
    }

    pb = gst_element_factory_make("playbin3", NULL);
    if (!pb)
        pb = gst_element_factory_make("playbin", NULL);
    if (!pb) {
        JS_ThrowPlainError(ctx,
            "no playbin3 element: this GStreamer installation cannot play "
            "anything, which means its base plugins are not installed");
        return false;
    }

#ifdef MEDIA_VIDEO
    if (m->is_video) {
        GstElement   *sink = gst_element_factory_make("gtk4paintablesink", NULL);
        GdkPaintable *paintable = NULL;

        if (!sink) {
            g_object_unref(pb);
            JS_ThrowPlainError(ctx,
                "no gtk4paintablesink element: a Video needs GStreamer's GTK4 "
                "plugin, which ships in gst-plugins-rs -- sound alone needs no "
                "window and no plugin beyond the base ones (see AudioPlayer)");
            return false;
        }
        g_object_set(pb, "video-sink", sink, NULL);
        g_set_object(&m->sink, sink);
        /* No unref: the playbin takes the sink into one of its own bins,
         * which sinks the floating reference the factory gave us -- the
         * gst_bin_add ownership, not a gst_object_replace one. An unref here
         * destroys the sink while the playbin still points at it, and its
         * finalizer then touches freed memory (two GStreamer-CRITICALs at
         * teardown). Measured both ways: with the unref it dies, without it
         * the sink finalises with the pipeline and nothing leaks. */
        g_object_get(sink, "paintable", &paintable, NULL);
        if (!paintable) {
            g_clear_object(&m->sink);
            g_object_unref(pb);
            JS_ThrowPlainError(ctx, "the video sink produced no paintable");
            return false;
        }
        gtk_picture_set_paintable(GTK_PICTURE(m->picture), paintable);
        g_object_unref(paintable);
        m->attached = false;
    } else
#endif
    {
        /* Audio only, twice over: the flag keeps the video branch from ever
         * being decoded (0x1 is VIDEO in the playbin flags, kept in step with
         * the playbin documentation), and the fakesink catches whatever asks
         * for a video sink anyway. */
        guint flags = 0;

        g_object_get(pb, "flags", &flags, NULL);
        g_object_set(pb, "flags", flags & ~(guint)0x1, NULL);

        GstElement *fsink = gst_element_factory_make("fakesink", NULL);

        /* No unref either -- same ownership as above. */
        if (fsink)
            g_object_set(pb, "video-sink", fsink, NULL);
    }

    g_signal_connect(pb, "source-setup", G_CALLBACK(media_source_setup), m);
    bus = gst_element_get_bus(pb);
    m->bus_watch = gst_bus_add_watch(bus, media_bus_cb, m);
    g_object_unref(bus);

    m->playbin = pb;
    if (m->audio_fallback)
        engine_mute_branch(m);
    if (m->uri)
        g_object_set(pb, "uri", m->uri, NULL);
    engine_levels(m);
    return true;
}

static bool engine_start(JSContext *ctx, BtaMedia *m)
{
    if (!engine_ensure(ctx, m))
        return false;
    if (m->at_end) {
        /* Replay from the top. A live stream cannot seek; clearing the flag
         * and playing on is the honest answer (see Seek, which refuses). */
        gst_element_seek_simple(m->playbin, GST_FORMAT_TIME,
                                GST_SEEK_FLAG_FLUSH, 0);
        m->at_end = false;
    }

    /* NO_PREROLL is how a live source announces itself, and the only thing
     * that tells a stream that can buffer apart from a camera. */
    engine_prime(m);
    GstStateChangeReturn r = gst_element_set_state(m->playbin, GST_STATE_PLAYING);

    m->live = (r == GST_STATE_CHANGE_NO_PREROLL);
    return true;
}

static void engine_hold(BtaMedia *m)
{
    if (m->playbin)
        gst_element_set_state(m->playbin, GST_STATE_PAUSED);
}

/*
 * **A pipeline stopped before it had started is not started again.** The
 * playbin's playsink keeps the pads of the branches it was half way through
 * placing, and the next `Play` meets them: *"Padname sink_0 is not unique"*, and
 * then `gst_play_sink_do_reconfigure: assertion failed`, which is an abort of
 * the program. Measured on GStreamer 1.28.8, a `Stop` between 4 and 30 ms after
 * a `Play`. So that one is dropped, and `engine_ensure` builds another. Asked
 * of the state and not remembered: anything but settled -- a live source, a
 * failure -- is dropped too.
 */
static void engine_park(BtaMedia *m)
{
    if (!m->playbin)
        return;
    if (gst_element_get_state(m->playbin, NULL, NULL, 0) != GST_STATE_CHANGE_SUCCESS) {
        engine_teardown(m);
        return;
    }
    gst_element_set_state(m->playbin, GST_STATE_NULL);
    if (m->sink)
        gst_element_set_state(m->sink, GST_STATE_NULL);
}

static bool engine_seek(JSContext *ctx, BtaMedia *m, double seconds)
{
    if (!m->playbin || !engine_seekable(m)) {
        JS_ThrowTypeError(ctx, "Seek: this stream cannot seek");
        return false;
    }
    if (!gst_element_seek_simple(m->playbin, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH,
                                 (gint64)(seconds * GST_SECOND))) {
        JS_ThrowPlainError(ctx, "Seek: the seek failed");
        return false;
    }
    return true;
}

static void engine_uri(BtaMedia *m)
{
    if (m->playbin && m->uri)
        g_object_set(m->playbin, "uri", m->uri, NULL);
}

static void engine_levels(BtaMedia *m)
{
    if (m->playbin)
        g_object_set(m->playbin, "volume", m->volume, "mute", m->muted, NULL);
}

static double engine_position(BtaMedia *m)
{
    gint64 pos = 0;

    if (m->playbin && gst_element_query_position(m->playbin, GST_FORMAT_TIME, &pos))
        return media_seconds(pos);
    return 0;
}

static double engine_duration(BtaMedia *m)
{
    gint64 dur = GST_CLOCK_TIME_NONE;

    if (m->playbin && gst_element_query_duration(m->playbin, GST_FORMAT_TIME, &dur) &&
        GST_CLOCK_TIME_IS_VALID(dur))
        return media_seconds(dur);
    return -1;
}

static bool engine_seekable(BtaMedia *m)
{
    GstQuery *q  = gst_query_new_seeking(GST_FORMAT_TIME);
    gboolean  ok = FALSE;

    if (m->playbin && gst_element_query(m->playbin, q)) {
        GstFormat fmt = GST_FORMAT_UNDEFINED;

        gst_query_parse_seeking(q, &fmt, &ok, NULL, NULL);
    }
    gst_query_unref(q);
    return ok == TRUE;
}

static void engine_teardown(BtaMedia *m)
{
    /* Before anything else, like ExecJob's guard: a bus message landing on a
     * pipeline being freed is the use-after-free. Removing the watch from
     * inside its own dispatch is safe -- the current message completes. */
    if (m->bus_watch) {
        g_source_remove(m->bus_watch);
        m->bus_watch = 0;
    }
    if (m->playbin) {
        /* The state change is async: unref-ing while it is still in flight
         * finalises the playbin under its own feet (its finalizer touches
         * children being torn down -- two GStreamer-CRITICALs and, on some
         * machines, worse). Wait for NULL first, capped so a wedged network
         * source cannot hold teardown hostage. */
        gst_element_set_state(m->playbin, GST_STATE_NULL);
        gst_element_get_state(m->playbin, NULL, NULL, 2 * GST_SECOND);
        if (m->sink)
            gst_element_set_state(m->sink, GST_STATE_NULL);
        g_clear_object(&m->sink);
        g_clear_object(&m->playbin);
    }
}

/* ========================================================== the graph API
 *
 * `Media.Element` and the three classes behind it, against GStreamer. The
 * rules the players were paid for apply here too: a wrapper owns a reference,
 * teardown waits for NULL before unref-ing, and nothing asks an engine
 * whether it is playing.
 */

static void     elem_signal_marshal(GClosure *closure, GValue *ret,
                                    guint n_params, const GValue *params,
                                    gpointer hint, gpointer md);
static gboolean elem_call_run(gpointer data);
static GstBus  *elem_find_bus(BtaElem *e);
static void     bus_dispatch(BtaBus *b, GstMessage *msg);

/* Defined with the signals, below; the marshal and the idle meet at them. */
typedef struct ElemCall ElemCall;
static void elem_call_invoke(ElemCall *call);
static void elem_call_unref(ElemCall *call);

/*
 * **One watch per bus, and this is the measurement that made it so**: a bus
 * watch pops the messages it sees, so two watches on one bus *split* them --
 * the accounting side and a program's handler took turns, and a program that
 * subscribed to `eos` missed it every other run. The watch is shared: the
 * elements playing on it for their EOS/error accounting, the `Bus` wrappers
 * for their handlers, one `gst_bus_add_watch` underneath.
 *
 * Both lists hold borrowed pointers and are mutated only on the main loop;
 * `dispatch` counts the callback frame, so a teardown that empties the lists
 * from inside a dispatch lets the callback drop the watch, not itself.
 */
typedef struct MediaWatch {
    GstBus *bus;        /* one reference */
    guint   id;         /* the source */
    GList  *elems;      /* BtaElem* playing on this bus, borrowed */
    GList  *buses;      /* BtaBus* subscribed to this bus, borrowed */
    int     dispatch;
} MediaWatch;

static GHashTable *media_watches;   /* GstBus* -> MediaWatch* */

static gboolean media_watch_cb(GstBus *bus, GstMessage *msg, gpointer data);

static MediaWatch *media_watch_for(GstBus *bus, bool create)
{
    MediaWatch *w;

    if (!media_watches) {
        if (!create)
            return NULL;
        media_watches = g_hash_table_new(g_direct_hash, g_direct_equal);
    }
    w = g_hash_table_lookup(media_watches, bus);
    if (!w && create) {
        w       = g_new0(MediaWatch, 1);
        w->bus  = gst_object_ref(bus);
        w->id   = gst_bus_add_watch(bus, media_watch_cb, w);
        g_hash_table_insert(media_watches, w->bus, w);
    }
    return w;
}

/* Only when both lists are empty and no frame is dispatching. Removing the
 * source from inside its own dispatch is safe (engine_teardown's note). */
static void media_watch_release(MediaWatch *w)
{
    if (w->dispatch || w->elems || w->buses)
        return;
    if (w->id)
        g_source_remove(w->id);
    g_hash_table_remove(media_watches, w->bus);
    gst_object_unref(w->bus);
    g_free(w);
}

static void elem_watch_join(BtaElem *e)
{
    GstBus     *bus = elem_find_bus(e);
    MediaWatch *w;

    if (!bus)
        return;
    w = media_watch_for(bus, TRUE);
    gst_object_unref(bus);
    if (!g_list_find(w->elems, e))
        w->elems = g_list_prepend(w->elems, e);
}

static void elem_watch_leave(BtaElem *e)
{
    MediaWatch *w;
    GstBus     *bus;

    if (!media_watches || !e->element)
        return;
    bus = elem_find_bus(e);
    if (!bus)
        return;
    w = media_watch_for(bus, FALSE);
    gst_object_unref(bus);
    if (!w)
        return;
    w->elems = g_list_remove(w->elems, e);
    media_watch_release(w);
}

static void bus_watch_join(BtaBus *b)
{
    MediaWatch *w = media_watch_for(b->bus, TRUE);

    if (!g_list_find(w->buses, b))
        w->buses = g_list_prepend(w->buses, b);
}

static void bus_watch_leave(BtaBus *b)
{
    MediaWatch *w;

    if (!media_watches)
        return;
    w = media_watch_for(b->bus, FALSE);
    if (!w)
        return;
    w->buses = g_list_remove(w->buses, b);
    media_watch_release(w);
}

struct MediaHeld { JSContext *ctx; JSValue value; };

/*
 * Inside a C-initiated state change or unref -- a teardown, a finaliser, the
 * error accounting below -- a signal emitted on the main thread is *queued*,
 * never delivered inline: `elem_teardown` runs from the finaliser, and taking
 * a pipeline to Null there makes a `decodebin` emit `pad-removed` on this
 * thread. Delivered inline, the handler ran inside the QuickJS finaliser, and
 * one that allocated crashed the process (measured: a `pad-removed` handler
 * building a thousand objects, segfault right after the EOS that released the
 * pipeline's last reference).
 */
static int media_no_inline;

/* The one watch. Accounting runs first and only collects -- the keepalive
 * JSValues are freed *after* the program's handlers have run, because
 * dropping one may finalise the wrapper it belongs to, and nothing may do
 * that under a list walk.
 *
 * **The Bus wrappers are walked from a copy, each held for the dispatch.** A
 * handler may unsubscribe any wrapper on this bus, which unlinks it from
 * `w->buses` -- measured: `b3.On("eos", null)` from b2's handler freed the
 * very link the walk had read as its next, and the process died. The copy
 * holds a reference on every wrapper, so none is finalised under the walk,
 * and the references go with the elements' keepalives at the end.
 *
 * **An element answered here is held to the end too**, and leaves the watch
 * only if no handler asked it to play again: an `eos` handler that restarts
 * the pipeline (`State = "Null"; State = "Playing"`) re-joined a watch it
 * had not yet left, and the leave after the handlers took it out for good --
 * so its next EOS answered nothing and a console program never ended. */
static gboolean media_watch_cb(GstBus *gstbus, GstMessage *msg, gpointer data)
{
    MediaWatch      *w    = data;
    GstMessageType   type = GST_MESSAGE_TYPE(msg);
    GArray          *held = g_array_new(FALSE, FALSE, sizeof(struct MediaHeld));
    GPtrArray       *buses = g_ptr_array_new();
    GList           *leaving = NULL;

    (void)gstbus;
    w->dispatch++;

    if (w->elems && (type == GST_MESSAGE_EOS || type == GST_MESSAGE_ERROR ||
                     type == GST_MESSAGE_ASYNC_DONE)) {
        for (GList *l = w->elems; l; l = l->next) {
            BtaElem *e = l->data;

            if (e->dead || !e->hold_play)
                continue;
            /* `async-done` answers only a preroll this element asked for,
             * and only its own: a playing graph posts one too, and a child's
             * is not the pipeline's. */
            if (type == GST_MESSAGE_ASYNC_DONE &&
                (!e->hold_preroll || !e->element ||
                 GST_MESSAGE_SRC(msg) != GST_OBJECT(e->element)))
                continue;
            e->hold_play    = false;
            e->hold_preroll = false;
            if (type == GST_MESSAGE_ERROR && e->element) {
                media_no_inline++;
                gst_element_set_state(e->element, GST_STATE_NULL);
                media_no_inline--;
            }
            /* The play keepalive moves to `held`: released after the
             * handlers, and holding `e` alive until the leave below. Every
             * element on `w->elems` that plays has one (elem_set_state). */
            if (!JS_IsUndefined(e->self) && e->ctx) {
                struct MediaHeld h = { e->ctx, e->self };

                e->self = JS_UNDEFINED;
                g_array_append_val(held, h);
                leaving = g_list_prepend(leaving, e);
            }
        }
    }
    for (GList *l = w->buses; l; l = l->next) {
        BtaBus *b = l->data;

        if (b->dead || !b->claim || !b->ctx)
            continue;
        struct MediaHeld h = { b->ctx, JS_DupValue(b->ctx, b->claim->value) };

        g_array_append_val(held, h);
        g_ptr_array_add(buses, b);
    }
    for (guint i = 0; i < buses->len; i++)
        bus_dispatch(buses->pdata[i], msg);    /* each held: none finalised */
    g_ptr_array_free(buses, TRUE);
    for (GList *l = leaving; l; l = l->next) {
        BtaElem *e = l->data;

        if (!e->dead && !e->hold_play)
            elem_watch_leave(e);
    }
    g_list_free(leaving);
    for (guint i = 0; i < held->len; i++) {
        struct MediaHeld *h = &g_array_index(held, struct MediaHeld, i);

        JS_FreeValue(h->ctx, h->value);
    }
    g_array_free(held, TRUE);
    w->dispatch--;
    media_watch_release(w);     /* the last line: it may free w */
    return TRUE;
}

static JSValue elem_wrap_owned(JSContext *ctx, GstElement *element)
{
    JSValue proto = JS_GetClassProto(ctx, element_class_id);
    JSValue obj   = JS_NewObjectProtoClass(ctx, proto, element_class_id);

    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj)) {
        gst_object_unref(element);
        return obj;
    }

    BtaElem *e = g_new0(BtaElem, 1);

    e->ctx     = ctx;
    e->element = element;   /* the reference is taken, not shared */
    e->state   = GST_STATE_NULL;
    e->self    = JS_UNDEFINED;
    elements_live = g_list_prepend(elements_live, e);
    JS_SetOpaque(obj, e);
    return obj;
}

static JSValue pad_wrap_owned(JSContext *ctx, GstPad *pad)
{
    JSValue proto = JS_GetClassProto(ctx, pad_class_id);
    JSValue obj   = JS_NewObjectProtoClass(ctx, proto, pad_class_id);

    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj)) {
        gst_object_unref(pad);
        return obj;
    }

    BtaPad *p = g_new0(BtaPad, 1);

    p->ctx = ctx;
    p->pad = pad;
    JS_SetOpaque(obj, p);
    return obj;
}

/* Both references are taken. */
static JSValue bus_wrap_owned(JSContext *ctx, GstBus *bus, GstElement *pipeline)
{
    JSValue proto = JS_GetClassProto(ctx, bus_class_id);
    JSValue obj   = JS_NewObjectProtoClass(ctx, proto, bus_class_id);

    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj)) {
        gst_object_unref(bus);
        gst_object_unref(pipeline);
        return obj;
    }

    BtaBus *b = g_new0(BtaBus, 1);

    b->ctx      = ctx;
    b->bus      = bus;
    b->pipeline = pipeline;
    for (int i = 0; i < (int)G_N_ELEMENTS(MEDIA_BUS_TYPES); i++)
        b->handlers[i] = JS_UNDEFINED;
    buses_live = g_list_prepend(buses_live, b);
    JS_SetOpaque(obj, b);
    return obj;
}

static bool state_index(JSContext *ctx, JSValueConst val, int *out)
{
    const char *name = JS_ToCString(ctx, val);

    if (!name)
        return false;
    for (int i = GST_STATE_NULL; i <= GST_STATE_PLAYING; i++) {
        if (!g_ascii_strcasecmp(name, MEDIA_STATES[i])) {
            *out = i;
            JS_FreeCString(ctx, name);
            return true;
        }
    }
    JS_ThrowRangeError(ctx, "State: '%s' is not Null, Ready, Paused or Playing",
                       name);
    JS_FreeCString(ctx, name);
    return false;
}

/* The first pipeline at or above this element, with a reference; NULL for
 * an element in none. */
static GstElement *elem_pipeline_of(GstElement *element)
{
    GstObject *node = gst_object_ref(GST_OBJECT(element));

    while (node && !GST_IS_PIPELINE(node)) {
        GstObject *up = gst_object_get_parent(node);

        gst_object_unref(node);
        node = up;
    }
    return node ? GST_ELEMENT(node) : NULL;
}

/* The bus of the pipeline this element is in. **Not `gst_element_get_bus`**:
 * measured, a child's own call answers the bin's internal child bus -- a
 * different object nothing is posted to the application's side of. The walk
 * goes up to the first pipeline, which is the one that owns the bus. */
static GstBus *elem_find_bus(BtaElem *e)
{
    GstElement *pipe = elem_pipeline_of(e->element);
    GstBus     *bus  = NULL;

    if (pipe) {
        bus = gst_pipeline_get_bus(GST_PIPELINE(pipe));
        gst_object_unref(pipe);
    }
    return bus;
}

/* Who holds a claim for something on this pipeline: a live wrapper of the
 * pipeline itself, or NULL when there is none (the claim is then a
 * self-hold). One that is playing first; otherwise the oldest, since a
 * later wrapper of the same pipeline is likelier a signal's passing argument
 * than the program's own (`elements_live` is newest first). */
static BtaElem *media_owner_for(GstElement *pipeline)
{
    BtaElem *oldest = NULL;

    if (!pipeline)
        return NULL;
    for (GList *l = elements_live; l; l = l->next) {
        BtaElem *e = l->data;

        if (e->dead || e->element != pipeline)
            continue;
        if (e->hold_play)
            return e;
        oldest = e;
    }
    return oldest;
}

/* The subscriptions' claim on an element: held by its pipeline's wrapper, by
 * nobody when it is in no pipeline (Add hands it over later), and not at all
 * when the element *is* the pipeline -- its own handlers are marked by its
 * own object, and live exactly as long as it does. */
static void elem_claim_subs(JSContext *ctx, BtaElem *e, JSValueConst this_val)
{
    GstElement *pipe;
    BtaElem    *owner;

    if (e->sub_claim)
        return;
    pipe = elem_pipeline_of(e->element);
    if (pipe == e->element) {
        gst_object_unref(pipe);
        return;
    }
    owner = media_owner_for(pipe);
    if (pipe)
        gst_object_unref(pipe);
    media_claim_make(ctx, &e->sub_claim, owner == e ? NULL : owner, this_val);
}

static bool element_has_sometimes(GstElement *element)
{
    GList *templates = gst_element_class_get_pad_template_list(
                           GST_ELEMENT_GET_CLASS(element));

    for (GList *l = templates; l; l = l->next) {
        if (GST_PAD_TEMPLATE_PRESENCE(l->data) == GST_PAD_SOMETIMES)
            return true;
    }
    return false;
}

static JSValue elem_refuse_value(JSContext *ctx, const char *name, GType type)
{
    return JS_ThrowPlainError(ctx,
        "'%s' holds a %s, and this surface carries no such value",
        name, g_type_name(type));
}

/* A value, converted to the GValue a property wants: `*out` is initialised
 * and filled when this answers undefined, and untouched when it throws.
 * Everything is refused loudly: the silence of `gst_util_set_object_arg` --
 * gst-launch's own setter, measured as a no-op for a name or a text it does
 * not know -- is the one thing this cannot borrow. **So is a value outside
 * the property's own range**: `g_object_set_property` answers one with a
 * GLib-CRITICAL and keeps the old value (measured: `volume` set to 20 read
 * back 1), so the spec validates it here first. */
static JSValue elem_convert(JSContext *ctx, GParamSpec *ps, const char *name,
                            JSValueConst val, GValue *out)
{
    GType   type = G_PARAM_SPEC_VALUE_TYPE(ps);
    GValue  gval = G_VALUE_INIT;
    JSValue r    = JS_UNDEFINED;

    g_value_init(&gval, type);

    if (type == G_TYPE_BOOLEAN) {
        g_value_set_boolean(&gval, JS_ToBool(ctx, val) > 0);
    } else if (type == G_TYPE_INT) {
        gint32 n;

        if (!bta_to_int(ctx, val, name, &n)) {
            r = JS_EXCEPTION;
            goto out;
        }
        GParamSpecInt *nps = G_PARAM_SPEC_INT(ps);

        if (n < nps->minimum || n > nps->maximum) {
            r = JS_ThrowRangeError(ctx, "'%s' runs from %d to %d",
                                   name, nps->minimum, nps->maximum);
            goto out;
        }
        g_value_set_int(&gval, n);
    } else if (type == G_TYPE_UINT) {
        /* A number and not bta_to_int: a guint runs past what an int32 holds. */
        double d;

        if (!bta_to_number(ctx, val, name, &d)) {
            r = JS_EXCEPTION;
            goto out;
        }
        GParamSpecUInt *nps = G_PARAM_SPEC_UINT(ps);

        if (d < (double)nps->minimum || d > (double)nps->maximum) {
            r = JS_ThrowRangeError(ctx, "'%s' runs from %u to %u",
                                   name, nps->minimum, nps->maximum);
            goto out;
        }
        g_value_set_uint(&gval, (guint)d);
    } else if (type == G_TYPE_INT64 || type == G_TYPE_UINT64) {
        double d;

        if (!bta_to_number(ctx, val, name, &d)) {
            r = JS_EXCEPTION;
            goto out;
        }
        if (d > 9007199254740992.0 || d < -9007199254740992.0 ||
            d != (double)(gint64)d || (type == G_TYPE_UINT64 && d < 0)) {
            r = JS_ThrowPlainError(ctx,
                "'%s' takes a whole 64-bit number up to 2^53", name);
            goto out;
        }
        if (type == G_TYPE_INT64)
            g_value_set_int64(&gval, (gint64)d);
        else
            g_value_set_uint64(&gval, (guint64)d);
    } else if (type == G_TYPE_FLOAT || type == G_TYPE_DOUBLE) {
        double d;

        if (!bta_to_number(ctx, val, name, &d)) {
            r = JS_EXCEPTION;
            goto out;
        }
        if (type == G_TYPE_FLOAT)
            g_value_set_float(&gval, (gfloat)d);
        else
            g_value_set_double(&gval, d);
    } else if (type == G_TYPE_STRING) {
        size_t      len = 0;
        const char *s   = JS_ToCStringLen(ctx, &len, val);

        if (!s) {
            r = JS_EXCEPTION;
            goto out;
        }
        if (strlen(s) != len) {
            JS_FreeCString(ctx, s);
            r = JS_ThrowPlainError(ctx,
                "'%s' cannot hold a NUL in the middle", name);
            goto out;
        }
        g_value_set_string(&gval, s);
        JS_FreeCString(ctx, s);
    } else if (G_TYPE_IS_ENUM(type)) {
        const char *nick = JS_ToCString(ctx, val);
        GEnumClass *ec;
        GEnumValue *ev;

        if (!nick) {
            r = JS_EXCEPTION;
            goto out;
        }
        ec = g_type_class_ref(type);
        ev = g_enum_get_value_by_nick(ec, nick);
        if (!ev) {
            GString *all = g_string_new(NULL);

            for (guint i = 0; i < ec->n_values; i++) {
                if (all->len)
                    g_string_append(all, ", ");
                g_string_append(all, ec->values[i].value_nick);
            }
            r = JS_ThrowRangeError(ctx, "'%s' does not take '%s' -- one of %s",
                                   name, nick, all->str);
            g_string_free(all, TRUE);
        } else {
            g_value_set_enum(&gval, ev->value);
        }
        g_type_class_unref(ec);
        JS_FreeCString(ctx, nick);
        if (JS_IsException(r))
            goto out;
    } else if (G_TYPE_IS_FLAGS(type)) {
        const char  *text  = JS_ToCString(ctx, val);
        GFlagsClass *fc;
        gchar      **parts;
        guint        bits  = 0;
        bool         bad   = false;

        if (!text) {
            r = JS_EXCEPTION;
            goto out;
        }
        fc    = g_type_class_ref(type);
        parts = g_strsplit(text, "+", -1);
        for (int i = 0; parts[i] && !bad; i++) {
            gchar       *piece = g_strstrip(parts[i]);
            GFlagsValue *fv    = g_flags_get_value_by_nick(fc, piece);

            if (!fv) {
                GString *all = g_string_new(NULL);

                for (guint j = 0; j < fc->n_values; j++) {
                    if (all->len)
                        g_string_append(all, ", ");
                    g_string_append(all, fc->values[j].value_nick);
                }
                r = JS_ThrowRangeError(ctx,
                    "'%s' does not take '%s' -- flag names joined by +: %s",
                    name, piece, all->str);
                g_string_free(all, TRUE);
                bad = true;
            } else {
                bits |= fv->value;
            }
        }
        g_strfreev(parts);
        g_type_class_unref(fc);
        JS_FreeCString(ctx, text);
        if (bad)
            goto out;
        g_value_set_flags(&gval, bits);
    } else if (type == GST_TYPE_FRACTION) {
        const char *text = JS_ToCString(ctx, val);

        if (!text) {
            r = JS_EXCEPTION;
            goto out;
        }
        if (!gst_value_deserialize(&gval, text))
            r = JS_ThrowPlainError(ctx,
                "'%s' takes a fraction like 30/1, not '%s'", name, text);
        JS_FreeCString(ctx, text);
        if (JS_IsException(r))
            goto out;
    } else if (type == GST_TYPE_CAPS) {
        const char *text = JS_ToCString(ctx, val);
        GstCaps    *caps;

        if (!text) {
            r = JS_EXCEPTION;
            goto out;
        }
        caps = gst_caps_from_string(text);
        if (!caps || gst_caps_is_empty(caps)) {
            if (caps)
                gst_caps_unref(caps);
            r = JS_ThrowPlainError(ctx,
                "'%s' takes caps text like video/x-raw, not '%s'", name, text);
        } else {
            g_value_take_boxed(&gval, caps);
        }
        JS_FreeCString(ctx, text);
        if (JS_IsException(r))
            goto out;
    } else {
        r = elem_refuse_value(ctx, name, type);
        goto out;
    }

    if (g_param_value_validate(ps, &gval)) {
        r = JS_ThrowRangeError(ctx, "'%s' is outside the range it takes -- "
                               "gst-inspect-1.0 prints it", name);
        goto out;
    }
    *out = gval;    /* moved, not copied: nothing below unsets it */
    return JS_UNDEFINED;
out:
    g_value_unset(&gval);
    return r;
}

/* A property, by name, onto a made element. */
static JSValue elem_store(JSContext *ctx, BtaElem *e, const char *name,
                          JSValueConst val)
{
    GObjectClass *klass = G_OBJECT_GET_CLASS(e->element);
    GParamSpec   *ps    = g_object_class_find_property(klass, name);
    GValue        gval  = G_VALUE_INIT;
    JSValue       r;

    if (!ps)
        return JS_ThrowPlainError(ctx, "there is no property '%s' on a %s",
                                  name, G_OBJECT_TYPE_NAME(e->element));
    if (!(ps->flags & G_PARAM_WRITABLE))
        return JS_ThrowPlainError(ctx, "the property '%s' is read-only", name);
    if (ps->flags & G_PARAM_CONSTRUCT_ONLY)
        return JS_ThrowPlainError(ctx,
            "'%s' can only be given where the element is made -- pass it in "
            "the table of Media.Element", name);
    r = elem_convert(ctx, ps, name, val, &gval);
    if (JS_IsException(r))
        return r;
    g_object_set_property(G_OBJECT(e->element), name, &gval);
    g_value_unset(&gval);
    return JS_UNDEFINED;
}

/* The reading road, in the spellings `Set` takes: built from the class, not
 * from `gst_value_serialize` -- measured, that one answers caps in the
 * escaped launch form and flags by their long name. */
static JSValue elem_load(JSContext *ctx, BtaElem *e, const char *name)
{
    GObjectClass *klass = G_OBJECT_GET_CLASS(e->element);
    GParamSpec   *ps    = g_object_class_find_property(klass, name);
    GType         type;
    GValue        gval = G_VALUE_INIT;
    JSValue       r;

    if (!ps)
        return JS_ThrowPlainError(ctx, "there is no property '%s' on a %s",
                                  name, G_OBJECT_TYPE_NAME(e->element));
    if (!(ps->flags & G_PARAM_READABLE))
        return JS_ThrowPlainError(ctx, "the property '%s' is write-only", name);

    type = G_PARAM_SPEC_VALUE_TYPE(ps);
    g_value_init(&gval, type);
    g_object_get_property(G_OBJECT(e->element), name, &gval);

    if (type == G_TYPE_BOOLEAN) {
        r = JS_NewBool(ctx, g_value_get_boolean(&gval));
    } else if (type == G_TYPE_INT) {
        r = JS_NewInt32(ctx, g_value_get_int(&gval));
    } else if (type == G_TYPE_UINT) {
        r = JS_NewUint32(ctx, g_value_get_uint(&gval));
    } else if (type == G_TYPE_INT64) {
        gint64 v = g_value_get_int64(&gval);

        if (v > 9007199254740992LL || v < -9007199254740992LL)
            r = JS_ThrowPlainError(ctx,
                "'%s' is a 64-bit value past 2^53, which a number here cannot "
                "carry", name);
        else
            r = JS_NewInt64(ctx, v);
    } else if (type == G_TYPE_UINT64) {
        guint64 v = g_value_get_uint64(&gval);

        if (v > 9007199254740992ULL)
            r = JS_ThrowPlainError(ctx,
                "'%s' is a 64-bit value past 2^53, which a number here cannot "
                "carry", name);
        else
            r = JS_NewInt64(ctx, (int64_t)v);
    } else if (type == G_TYPE_FLOAT) {
        r = JS_NewFloat64(ctx, g_value_get_float(&gval));
    } else if (type == G_TYPE_DOUBLE) {
        r = JS_NewFloat64(ctx, g_value_get_double(&gval));
    } else if (type == G_TYPE_STRING) {
        const gchar *s = g_value_get_string(&gval);

        r = JS_NewString(ctx, s ? s : "");
    } else if (G_TYPE_IS_ENUM(type)) {
        GEnumClass *ec = g_type_class_peek(type);
        GEnumValue *ev = g_enum_get_value(ec, g_value_get_enum(&gval));

        r = JS_NewString(ctx, (ev && ev->value_nick[0]) ? ev->value_nick : "?");
    } else if (G_TYPE_IS_FLAGS(type)) {
        GFlagsClass *fc = g_type_class_peek(type);
        guint        v  = g_value_get_flags(&gval);
        GString     *s  = g_string_new(NULL);

        for (guint i = 0; i < fc->n_values; i++) {
            GFlagsValue *fv = &fc->values[i];

            if (fv->value && fv->value_nick[0] &&
                (v & fv->value) == fv->value) {
                if (s->len)
                    g_string_append_c(s, '+');
                g_string_append(s, fv->value_nick);
                v &= ~fv->value;
            }
        }
        if (v) {
            gchar *rest = g_strdup_printf("%s0x%x", s->len ? "+" : "", v);

            g_string_append(s, rest);
            g_free(rest);
        }
        r = JS_NewString(ctx, s->str);
        g_string_free(s, TRUE);
    } else if (type == GST_TYPE_FRACTION) {
        gchar *text = g_strdup_printf("%d/%d",
                                      gst_value_get_fraction_numerator(&gval),
                                      gst_value_get_fraction_denominator(&gval));

        r = JS_NewString(ctx, text);
        g_free(text);
    } else if (type == GST_TYPE_CAPS) {
        GstCaps *caps = g_value_get_boxed(&gval);

        if (!caps || gst_caps_is_empty(caps)) {
            r = JS_NewString(ctx, "");
        } else {
            gchar *text = gst_caps_to_string(caps);

            r = JS_NewString(ctx, text);
            g_free(text);
        }
    } else {
        r = elem_refuse_value(ctx, name, type);
    }

    g_value_unset(&gval);
    return r;
}

/*
 * Built from the factory with the table's construct-only properties *in* the
 * construction -- the only place GObject takes them -- and the rest through
 * `Set` afterwards, in the table's order. Before this, the construct-only
 * refusal told a program to pass the property here, and here refused it the
 * same way: a sentence pointing at a door that was not there.
 * `gst_element_factory_create_with_properties` is GStreamer 1.20 (CI's floor,
 * Ubuntu 24.04, is 1.24); an older one refuses naming the version.
 */
static JSValue media_element(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv)
{
    const char        *type;
    GstElementFactory *found;
    GstPluginFeature  *loaded;
    JSPropertyEnum    *tab   = NULL;
    uint32_t           len   = 0;
    gchar            **names = NULL;   /* the construct-only ones */
    GValue            *vals  = NULL;
    bool              *early = NULL;   /* per table entry: given at construction */
    guint              n     = 0;
    bool               table;
    GstElement        *el;
    JSValue            obj = JS_UNDEFINED;
    JSValue            err = JS_UNDEFINED;

    (void)this_val;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Element expects (type, [properties])");
    type = JS_ToCString(ctx, argv[0]);
    if (!type)
        return JS_EXCEPTION;

    /* Lazily, like the players (engine_ensure): the registry is not there
     * before this, and everything else under `Media` needs an element first. */
    if (!gst_is_initialized())
        gst_init(NULL, NULL);

    found  = gst_element_factory_find(type);
    loaded = found ? gst_plugin_feature_load(GST_PLUGIN_FEATURE(found)) : NULL;
    if (found)
        gst_object_unref(found);
    if (!loaded) {
        JSValue r = JS_ThrowPlainError(ctx,
            "there is no element type '%s': its plugin is not installed, or "
            "the name is misspelled -- gst-inspect-1.0 lists what is here",
            type);

        JS_FreeCString(ctx, type);
        return r;
    }

    table = argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1]);
    if (table) {
        GObjectClass *klass;

        if (!JS_IsObject(argv[1])) {
            err = JS_ThrowTypeError(ctx,
                "Element: the second argument is a table of properties");
            goto out;
        }
        if (JS_GetOwnPropertyNames(ctx, &tab, &len, argv[1],
                                   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
            err = JS_EXCEPTION;
            goto out;
        }
        names = g_new0(gchar *, len + 1);
        vals  = g_new0(GValue, len + 1);
        early = g_new0(bool, len + 1);
        klass = g_type_class_ref(gst_element_factory_get_element_type(
                                     GST_ELEMENT_FACTORY(loaded)));
        for (uint32_t i = 0; i < len && !JS_IsException(err); i++) {
            const char *name = JS_AtomToCString(ctx, tab[i].atom);
            GParamSpec *ps;
            JSValue     val;

            if (!name) {
                err = JS_EXCEPTION;
                break;
            }
            ps = g_object_class_find_property(klass, name);
            if (ps && (ps->flags & G_PARAM_WRITABLE) &&
                (ps->flags & G_PARAM_CONSTRUCT_ONLY)) {
                val = JS_GetProperty(ctx, argv[1], tab[i].atom);
                if (JS_IsException(val)) {
                    err = JS_EXCEPTION;
                } else {
                    err = elem_convert(ctx, ps, name, val, &vals[n]);
                    JS_FreeValue(ctx, val);
                    if (!JS_IsException(err)) {
                        names[n++] = g_strdup(name);
                        early[i]   = true;
                    }
                }
            }
            JS_FreeCString(ctx, name);
        }
        g_type_class_unref(klass);
        if (JS_IsException(err))
            goto out;
    }

#if GST_CHECK_VERSION(1, 20, 0)
    el = gst_element_factory_create_with_properties(
             GST_ELEMENT_FACTORY(loaded), n, (const gchar **)names, vals);
#else
    if (n) {
        err = JS_ThrowPlainError(ctx,
            "'%s' can only be given where the element is made, and this "
            "GStreamer is older than 1.20, which cannot", names[0]);
        goto out;
    }
    el = gst_element_factory_create(GST_ELEMENT_FACTORY(loaded), NULL);
#endif
    if (!el) {
        err = JS_ThrowPlainError(ctx, "a '%s' could not be made", type);
        goto out;
    }

    obj = elem_wrap_owned(ctx, gst_object_ref_sink(el));
    if (JS_IsException(obj)) {
        err = obj;
        obj = JS_UNDEFINED;
        goto out;
    }

    if (table) {
        BtaElem *e = JS_GetOpaque(obj, element_class_id);

        for (uint32_t i = 0; i < len && !JS_IsException(err); i++) {
            const char *name;
            JSValue     val;

            if (early[i])
                continue;
            name = JS_AtomToCString(ctx, tab[i].atom);
            if (!name) {
                err = JS_EXCEPTION;
                break;
            }
            val = JS_GetProperty(ctx, argv[1], tab[i].atom);
            if (JS_IsException(val)) {
                err = JS_EXCEPTION;
            } else {
                err = elem_store(ctx, e, name, val);   /* undefined or throw */
                JS_FreeValue(ctx, val);
            }
            JS_FreeCString(ctx, name);
        }
    }

out:
    JS_FreeCString(ctx, type);
    for (guint i = 0; i < n; i++) {
        g_free(names[i]);
        g_value_unset(&vals[i]);
    }
    g_free(names);
    g_free(vals);
    g_free(early);
    if (tab) {
        for (uint32_t i = 0; i < len; i++)
            JS_FreeAtom(ctx, tab[i].atom);
        js_free(ctx, tab);
    }
    gst_object_unref(loaded);
    if (JS_IsException(err)) {
        JS_FreeValue(ctx, obj);
        return err;
    }
    return obj;
}

static JSValue elem_set(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv)
{
    BtaElem    *e = elem_this(ctx, this_val);
    const char *name;
    JSValue     r;

    if (!e)
        return JS_EXCEPTION;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "Set expects (name, value)");
    name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;
    r = elem_store(ctx, e, name, argv[1]);
    JS_FreeCString(ctx, name);
    return r;
}

static JSValue elem_get(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv)
{
    BtaElem    *e = elem_this(ctx, this_val);
    const char *name;
    JSValue     r;

    if (!e)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Get expects (name)");
    name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;
    r = elem_load(ctx, e, name);
    JS_FreeCString(ctx, name);
    return r;
}

static JSValue elem_add(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv)
{
    BtaElem   *bin = elem_this(ctx, this_val);
    BtaElem   *child;
    GstObject *parent;

    if (!bin)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Add expects (child)");
    child = JS_GetOpaque(argv[0], element_class_id);
    if (!child || child->dead)
        return JS_ThrowTypeError(ctx, "Add: the argument is not an Element");
    if (child == bin)
        return JS_ThrowPlainError(ctx, "Add: '%s' cannot go into itself",
                                  GST_OBJECT_NAME(bin->element));
    if (!GST_IS_BIN(bin->element))
        return JS_ThrowPlainError(ctx,
            "Add: a %s is not a bin or a pipeline -- only those take children",
            G_OBJECT_TYPE_NAME(bin->element));
    parent = gst_object_get_parent(GST_OBJECT(child->element));
    if (parent) {
        JSValue r = JS_ThrowPlainError(ctx, "Add: '%s' is already in '%s'",
                                       GST_OBJECT_NAME(child->element),
                                       GST_OBJECT_NAME(parent));

        gst_object_unref(parent);
        return r;
    }
    if (!gst_bin_add(GST_BIN(bin->element), child->element))
        return JS_ThrowPlainError(ctx,
            "Add: '%s' cannot go into '%s'", GST_OBJECT_NAME(child->element),
            GST_OBJECT_NAME(bin->element));

    /* The state, which gst_bin_add leaves to the caller: measured, a child
     * added to a PLAYING pipeline stays in NULL until this. */
    gst_element_sync_state_with_parent(child->element);

    /* A child subscribed before it had a pipeline holds its own claim; the
     * pipeline's wrapper takes it over now, so it is collectable with it. */
    if (child->sub_claim && !child->sub_claim->owner) {
        GstElement *pipe = elem_pipeline_of(child->element);

        if (pipe) {
            BtaElem *owner = media_owner_for(pipe);

            if (owner && owner != child)
                media_claim_rehome(child->sub_claim, owner);
            gst_object_unref(pipe);
        }
    }
    return JS_DupValue(ctx, argv[0]);
}

static JSValue elem_link(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv)
{
    BtaElem    *a = elem_this(ctx, this_val);
    BtaElem    *b;
    const char *from = NULL;
    const char *to   = NULL;
    GstObject  *pa;
    GstObject  *pb;
    gboolean    ok;
    JSValue     r = JS_UNDEFINED;

    if (!a)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Link expects (other, [from], [to])");
    b = JS_GetOpaque(argv[0], element_class_id);
    if (!b || b->dead)
        return JS_ThrowTypeError(ctx, "Link: the argument is not an Element");
    if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
        from = JS_ToCString(ctx, argv[1]);
        if (!from)
            return JS_EXCEPTION;
    }
    if (argc > 2 && !JS_IsUndefined(argv[2]) && !JS_IsNull(argv[2])) {
        to = JS_ToCString(ctx, argv[2]);
        if (!to) {
            JS_FreeCString(ctx, from);
            return JS_EXCEPTION;
        }
    }

    /* Both must be in one pipeline already: measured in the source, the add
     * that follows a free link unlinks the pads, in silence. */
    pa = gst_object_get_parent(GST_OBJECT(a->element));
    pb = gst_object_get_parent(GST_OBJECT(b->element));
    if (!pa || !pb) {
        r = JS_ThrowPlainError(ctx,
            "Link: '%s' and '%s' must both be in one pipeline first -- "
            "adding an element to a bin unlinks its pads",
            GST_OBJECT_NAME(a->element), GST_OBJECT_NAME(b->element));
    } else if (pa != pb) {
        r = JS_ThrowPlainError(ctx, "Link: '%s' and '%s' are in different pipelines",
                               GST_OBJECT_NAME(a->element),
                               GST_OBJECT_NAME(b->element));
    } else {
        ok = gst_element_link_pads(a->element, from, b->element, to);
        if (!ok) {
            gchar *hint = NULL;

            if (element_has_sometimes(a->element))
                hint = g_strdup_printf("%s's pads appear when the stream starts "
                                       "-- subscribe with On(\"pad-added\") and "
                                       "link there", GST_OBJECT_NAME(a->element));
            else if (element_has_sometimes(b->element))
                hint = g_strdup_printf("%s's pads appear when the stream starts "
                                       "-- subscribe with On(\"pad-added\") and "
                                       "link there", GST_OBJECT_NAME(b->element));
            if (hint) {
                r = JS_ThrowPlainError(ctx, "Link: '%s' and '%s' cannot meet: %s",
                                       GST_OBJECT_NAME(a->element),
                                       GST_OBJECT_NAME(b->element), hint);
                g_free(hint);
            } else {
                r = JS_ThrowPlainError(ctx, "Link: '%s' and '%s' have no pads "
                                       "that meet",
                                       GST_OBJECT_NAME(a->element),
                                       GST_OBJECT_NAME(b->element));
            }
        }
    }
    if (pa)
        gst_object_unref(pa);
    if (pb)
        gst_object_unref(pb);
    JS_FreeCString(ctx, from);
    JS_FreeCString(ctx, to);
    if (JS_IsException(r))
        return r;
    return JS_DupValue(ctx, argv[0]);
}

static JSValue elem_pad(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv)
{
    BtaElem    *e = elem_this(ctx, this_val);
    const char *name;
    GstPad     *pad;

    if (!e)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Pad expects (name)");
    name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;
    pad = gst_element_get_static_pad(e->element, name);
    JS_FreeCString(ctx, name);
    if (!pad)
        return JS_NULL;
    return pad_wrap_owned(ctx, pad);
}

static JSValue elem_eos(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv)
{
    BtaElem *e = elem_this(ctx, this_val);

    (void)argc; (void)argv;
    if (!e)
        return JS_EXCEPTION;
    if (!gst_element_send_event(e->element, gst_event_new_eos()))
        return JS_ThrowPlainError(ctx,
            "Eos: '%s' cannot take an end-of-stream yet -- nothing has "
            "started", GST_OBJECT_NAME(e->element));
    return JS_UNDEFINED;
}

/* Flushing and accurate: a seek to the keyframe would hand a thumbnail at
 * 10 s the picture at 7.5 s. The answer of `seek_simple` is whether the graph
 * took it -- a live source, or a graph still in Null or Ready, does not. */
static JSValue elem_seek(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv)
{
    BtaElem *e = elem_this(ctx, this_val);
    double   seconds;
    char     when[G_ASCII_DTOSTR_BUF_SIZE];

    if (!e)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Seek expects (seconds)");
    if (!bta_to_number(ctx, argv[0], "Seek's seconds", &seconds))
        return JS_EXCEPTION;
    /* `%g` is the locale's ("2,5" on a Spanish desktop): the sentence's
     * numbers go through g_ascii_formatd. */
    g_ascii_formatd(when, sizeof when, "%g", seconds);
    if (!(seconds >= 0) || seconds > 1e9)
        return JS_ThrowRangeError(ctx, "Seek: %s is not a time", when);
    /* Asked here and not left to GStreamer, which **accepts** a seek on a
     * graph in Null -- an empty pipeline answered true -- and keeps it for a
     * preroll that may never come: a seek that did nothing and said so would
     * be the one nobody can debug. */
    if (e->state != GST_STATE_PAUSED && e->state != GST_STATE_PLAYING)
        return JS_ThrowPlainError(ctx,
            "Seek: '%s' is %s -- a graph seeks once it is Paused or Playing "
            "(the bus's async-done says a paused one is ready)",
            GST_OBJECT_NAME(e->element), MEDIA_STATES[e->state]);
    if (!gst_element_seek_simple(e->element, GST_FORMAT_TIME,
                                 GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE,
                                 (gint64)(seconds * GST_SECOND)))
        return JS_ThrowPlainError(ctx,
            "Seek: '%s' cannot go to %s s -- a live source, or a graph with "
            "something in it that cannot seek (a muxer)",
            GST_OBJECT_NAME(e->element), when);

    /* A paused graph prerolls again at the new time and owes another
     * `async-done`: the claim of elem_set_state, taken again. Usually from
     * the handler of the first one, after media_watch_cb let that claim go
     * and before it decides whether to leave the watch -- which it then
     * does not. */
    if (e->state == GST_STATE_PAUSED) {
        GstBus *bus = elem_find_bus(e);

        if (bus) {
            gst_object_unref(bus);
            elem_watch_join(e);
            e->hold_play    = true;
            e->hold_preroll = true;
            elem_hold_self(ctx, e, this_val);
        }
    }
    return JS_UNDEFINED;
}

static JSValue elem_get_state(JSContext *ctx, JSValueConst this_val)
{
    BtaElem *e = elem_this(ctx, this_val);

    if (!e)
        return JS_EXCEPTION;
    return JS_NewString(ctx, MEDIA_STATES[e->state]);
}

/* Duration and Position are queries, asked now: unlike `State`, which says
 * what was asked, these are what the graph knows. `-1` is "it cannot say",
 * the players' word for a live stream. */
static JSValue elem_time_query(JSContext *ctx, JSValueConst this_val, bool length)
{
    BtaElem *e  = elem_this(ctx, this_val);
    gint64   ns = -1;
    gboolean ok;

    if (!e)
        return JS_EXCEPTION;
    ok = length ? gst_element_query_duration(e->element, GST_FORMAT_TIME, &ns)
                : gst_element_query_position(e->element, GST_FORMAT_TIME, &ns);
    return JS_NewFloat64(ctx, ok && ns >= 0 ? (double)ns / GST_SECOND : -1);
}

static JSValue elem_get_duration(JSContext *ctx, JSValueConst this_val)
{
    return elem_time_query(ctx, this_val, true);
}

static JSValue elem_get_position(JSContext *ctx, JSValueConst this_val)
{
    return elem_time_query(ctx, this_val, false);
}

/* The accounting is not its own watch: an element playing joins the shared
 * one for its bus, and EOS or an error takes it out again (`media_watch_cb`).
 * Keeping two watches on one bus splits the messages between them, which is
 * how this was found. */
static JSValue elem_set_state(JSContext *ctx, JSValueConst this_val,
                              JSValueConst val)
{
    BtaElem *e = elem_this(ctx, this_val);
    int      idx;

    if (!e)
        return JS_EXCEPTION;
    if (!state_index(ctx, val, &idx))
        return JS_EXCEPTION;

    GstStateChangeReturn change = gst_element_set_state(e->element, (GstState)idx);

    e->state = idx;
    if (idx != GST_STATE_NULL)
        e->asked = true;

    /* Playing is a claim on the program's life -- the players' `wants`.
     * **So is Paused while it prerolls**: the graph is still working, and
     * owes the program its `async-done` -- a `main` that paused to seek
     * (`Transcode`'s thumbnail) ended there, before the answer, leaving an
     * empty file. The claim ends at that `async-done` (media_watch_cb); a
     * paused graph that has prerolled is a deliberate hold, like any other
     * state. An element in no pipeline has no bus and holds nothing: there
     * is no answer it could be owed. */
    if (idx == GST_STATE_PLAYING ||
        (idx == GST_STATE_PAUSED && change == GST_STATE_CHANGE_ASYNC)) {
        GstBus *bus = elem_find_bus(e);

        if (bus) {
            gst_object_unref(bus);
            elem_watch_join(e);
            e->hold_play    = true;
            e->hold_preroll = idx == GST_STATE_PAUSED;
            elem_hold_self(ctx, e, this_val);
            return JS_UNDEFINED;
        }
    } else if (e->hold_play) {
        elem_watch_leave(e);
    }
    e->hold_play    = false;
    e->hold_preroll = false;
    elem_release_if_idle(e);   /* the last line: it may finalise e */
    return JS_UNDEFINED;
}

static JSValue elem_get_bus(JSContext *ctx, JSValueConst this_val)
{
    BtaElem    *e = elem_this(ctx, this_val);
    GstElement *pipe;

    if (!e)
        return JS_EXCEPTION;
    pipe = elem_pipeline_of(e->element);
    if (!pipe)
        return JS_NULL;
    return bus_wrap_owned(ctx, gst_pipeline_get_bus(GST_PIPELINE(pipe)), pipe);
}

/* ---------------------------------------------------------------- a pad */

static JSValue pad_get_name(JSContext *ctx, JSValueConst this_val)
{
    BtaPad *p = pad_this(ctx, this_val);

    if (!p)
        return JS_EXCEPTION;
    return JS_NewString(ctx, GST_OBJECT_NAME(p->pad));
}

static JSValue pad_get_caps(JSContext *ctx, JSValueConst this_val)
{
    BtaPad  *p = pad_this(ctx, this_val);
    GstCaps *caps;
    gchar   *text;
    JSValue  r;

    if (!p)
        return JS_EXCEPTION;
    caps = gst_pad_query_caps(p->pad, NULL);
    if (!caps || gst_caps_is_empty(caps)) {
        if (caps)
            gst_caps_unref(caps);
        return JS_NewString(ctx, "");
    }
    text = gst_caps_to_string(caps);
    r    = JS_NewString(ctx, text);
    g_free(text);
    gst_caps_unref(caps);
    return r;
}

/* Linking a pad: to another pad directly, or to an element -- in which case
 * a compatible pad is found for it, or requested from a template
 * (`gst_element_get_compatible_pad` does both). The failure says which of
 * GStreamer's reasons it was, in words. */
static JSValue pad_link(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv)
{
    BtaPad         *p = pad_this(ctx, this_val);
    BtaPad         *tp;
    BtaElem        *te = NULL;
    GstPad         *far;
    bool            owned = false;
    GstPadLinkReturn ret;
    JSValue          r = JS_UNDEFINED;

    if (!p)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Link expects (target)");

    tp = JS_GetOpaque(argv[0], pad_class_id);
    if (tp && !tp->dead) {
        far = tp->pad;
    } else {
        te = JS_GetOpaque(argv[0], element_class_id);
        if (!te || te->dead)
            return JS_ThrowTypeError(ctx,
                "Link: the argument is not a Pad or an Element");
        far = gst_element_get_compatible_pad(te->element, p->pad, NULL);
        if (!far)
            return JS_ThrowPlainError(ctx,
                "Link: there is no pad on '%s' that can take '%s'",
                GST_OBJECT_NAME(te->element), GST_OBJECT_NAME(p->pad));
        owned = true;
    }

    ret = gst_pad_link(p->pad, far);
    switch (ret) {
    case GST_PAD_LINK_OK:
        break;
    case GST_PAD_LINK_WRONG_HIERARCHY:
        r = JS_ThrowPlainError(ctx,
            "Link: '%s' and '%s' are not in the same pipeline",
            GST_OBJECT_NAME(p->pad), GST_OBJECT_NAME(far));
        break;
    case GST_PAD_LINK_WAS_LINKED:
        r = JS_ThrowPlainError(ctx, "Link: '%s' is already linked",
                               GST_OBJECT_NAME(p->pad));
        break;
    case GST_PAD_LINK_WRONG_DIRECTION:
        r = JS_ThrowPlainError(ctx, "Link: '%s' and '%s' face the same way",
                               GST_OBJECT_NAME(p->pad), GST_OBJECT_NAME(far));
        break;
    case GST_PAD_LINK_NOFORMAT:
        r = JS_ThrowPlainError(ctx,
            "Link: '%s' and '%s' have no format that meets",
            GST_OBJECT_NAME(p->pad), GST_OBJECT_NAME(far));
        break;
    case GST_PAD_LINK_NOSCHED:
        r = JS_ThrowPlainError(ctx,
            "Link: '%s' and '%s' have no scheduling in common",
            GST_OBJECT_NAME(p->pad), GST_OBJECT_NAME(far));
        break;
    default:
        r = JS_ThrowPlainError(ctx, "Link: '%s' refused '%s'",
                               GST_OBJECT_NAME(far), GST_OBJECT_NAME(p->pad));
        break;
    }
    if (JS_IsException(r)) {
        if (owned) {
            /* A pad requested for this link (a tee's src_%u, a muxer's
             * sink_%u) is given back: left on the element unlinked, a muxer
             * waits on it for data that never comes. */
            GstPadTemplate *tpl = gst_pad_get_pad_template(far);

            if (tpl && GST_PAD_TEMPLATE_PRESENCE(tpl) == GST_PAD_REQUEST)
                gst_element_release_request_pad(te->element, far);
            if (tpl)
                gst_object_unref(tpl);
            gst_object_unref(far);
        }
        return r;
    }
    /* The far pad, holding a reference of its own either way. */
    return pad_wrap_owned(ctx, owned ? far : gst_object_ref(far));
}

/* ------------------------------------------------------------- signals */

static bool elem_signal_ok(JSContext *ctx, BtaElem *e, const char *name)
{
    guint       sig = g_signal_lookup(name, G_OBJECT_TYPE(e->element));
    GSignalQuery q;

    if (!sig) {
        for (guint i = 0; i < G_N_ELEMENTS(MEDIA_BUS_TYPES); i++) {
            if (!strcmp(name, MEDIA_BUS_TYPES[i])) {
                JS_ThrowPlainError(ctx,
                    "a %s has no signal '%s' -- that is a bus message: "
                    "subscribe with Bus.On", G_OBJECT_TYPE_NAME(e->element),
                    name);
                return false;
            }
        }
        JS_ThrowPlainError(ctx, "a %s has no signal '%s'",
                           G_OBJECT_TYPE_NAME(e->element), name);
        return false;
    }
    g_signal_query(sig, &q);
    if (!q.signal_id) {
        JS_ThrowPlainError(ctx, "a %s has no signal '%s'",
                           G_OBJECT_TYPE_NAME(e->element), name);
        return false;
    }
    if (q.return_type != G_TYPE_NONE) {
        JS_ThrowPlainError(ctx,
            "'%s' on a %s answers a value, and a handler here cannot answer "
            "-- subscribe to a signal that returns nothing",
            name, G_OBJECT_TYPE_NAME(e->element));
        return false;
    }
    if (q.n_params > 8) {
        JS_ThrowPlainError(ctx,
            "'%s' on a %s hands over %u values, and a handler here takes at "
            "most eight", name, G_OBJECT_TYPE_NAME(e->element), q.n_params);
        return false;
    }
    for (guint i = 0; i < q.n_params; i++) {
        /* The type carries G_SIGNAL_TYPE_STATIC_SCOPE when the signal was
         * declared with it -- typefind's `have-type` caps are, and were
         * refused as "a GstCaps" until the bit was taken off. */
        GType t = q.param_types[i] & ~G_SIGNAL_TYPE_STATIC_SCOPE;

        if (t == G_TYPE_BOOLEAN || t == G_TYPE_INT || t == G_TYPE_UINT ||
            t == G_TYPE_INT64 || t == G_TYPE_UINT64 || t == G_TYPE_FLOAT ||
            t == G_TYPE_DOUBLE || t == G_TYPE_STRING || t == GST_TYPE_PAD ||
            t == GST_TYPE_ELEMENT || t == GST_TYPE_CAPS)
            continue;
        JS_ThrowPlainError(ctx,
            "'%s' on a %s hands over a %s, and this surface carries no such "
            "value", name, G_OBJECT_TYPE_NAME(e->element), g_type_name(t));
        return false;
    }
    return true;
}

/* The closure's reference on its subscription. GLib holds the closure across
 * every invocation, so this runs only after the last emission that was
 * already under way when the handler was disconnected -- on whatever thread
 * finished it, which is why the count is under the lock. */
static void elem_sub_closure_gone(gpointer data, GClosure *closure)
{
    (void)closure;
    elem_sub_unref(data);
}

static JSValue elem_on(JSContext *ctx, JSValueConst this_val, int argc,
                       JSValueConst *argv)
{
    BtaElem    *e = elem_this(ctx, this_val);
    const char *name;
    ElemSub    *sub;

    if (!e)
        return JS_EXCEPTION;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "On expects (signal, handler)");
    name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;

    if (!e->signals)
        e->signals = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, NULL);

    sub = g_hash_table_lookup(e->signals, name);
    if (JS_IsNull(argv[1]) || JS_IsUndefined(argv[1])) {
        JSValue ret = JS_DupValue(ctx, this_val);

        if (sub) {
            elem_sub_detach(sub);   /* a delivery on its way skips it */
            if (sub->id)
                g_signal_handler_disconnect(e->element, sub->id);
            sub->id = 0;
            JS_FreeValue(ctx, sub->handler);
            sub->handler = JS_UNDEFINED;
            g_hash_table_remove(e->signals, sub->name);
            elem_sub_unref(sub);    /* the table's */
        }
        JS_FreeCString(ctx, name);
        e->hold_subs = g_hash_table_size(e->signals) > 0;
        if (!e->hold_subs)
            media_claim_drop(&e->sub_claim);   /* `ret` holds the object */
        return ret;
    }
    if (!JS_IsFunction(ctx, argv[1])) {
        JSValue r = JS_ThrowTypeError(ctx,
            "the %s handler must be a function or null", name);

        JS_FreeCString(ctx, name);
        return r;
    }
    if (sub) {
        /* Replaced, not reconnected: the signal is already going. */
        JS_FreeValue(ctx, sub->handler);
        sub->handler = JS_DupValue(ctx, argv[1]);
        JS_FreeCString(ctx, name);
        return JS_DupValue(ctx, this_val);
    }
    if (!elem_signal_ok(ctx, e, name)) {
        JS_FreeCString(ctx, name);
        return JS_EXCEPTION;
    }

    sub          = g_new0(ElemSub, 1);
    sub->elem    = e;
    sub->name    = g_strdup(name);
    sub->refs    = 2;   /* the table's, and the closure's */
    sub->handler = JS_DupValue(ctx, argv[1]);
    {
        GClosure *closure = g_closure_new_simple(sizeof(GClosure), sub);

        g_closure_add_finalize_notifier(closure, sub, elem_sub_closure_gone);
        g_closure_set_marshal(closure, elem_signal_marshal);
        sub->id = g_signal_connect_closure(e->element, name, closure, FALSE);
    }
    g_hash_table_insert(e->signals, sub->name, sub);
    e->hold_subs = true;
    elem_claim_subs(ctx, e, this_val);
    JS_FreeCString(ctx, name);
    return JS_DupValue(ctx, this_val);
}

/* One value of one signal, copied off GStreamer's thread: scalars by value,
 * strings duplicated, objects and caps with references held until the
 * handler has run. */
typedef struct ElemCallArg {
    GType type;
    union {
        gboolean   b;
        gint       i;
        guint      u;
        gint64     i64;
        guint64    u64;
        gfloat     f;
        gdouble    d;
        gchar     *s;
        GstObject *obj;     /* GST_TYPE_PAD or GST_TYPE_ELEMENT */
        GstCaps   *caps;
    } v;
} ElemCallArg;

struct ElemCall {
    ElemSub     *sub;       /* one reference, dropped when this is freed */
    GSource     *source;    /* NULL for the inline (main thread) delivery */
    int          refs;      /* the emitter's, plus the source's while queued */
    bool         done;      /* the delivery ran; a waiting emitter may go */
    GMutex       mutex;     /* around refs/done; the cond is the wait's */
    GCond        cond;
    guint        n;
    ElemCallArg  args[8];
};

/* The marshal, on whatever thread GStreamer emitted from.
 *
 * **The emitting thread waits for the handler, capped.** Measured: a
 * delivery that only queues loses `pad-added` -- the source pushes before
 * the main loop gets there, and `wavparse` stops with "not-linked" -- and
 * `source-setup` would race its own credentials the same way. An emission
 * that is already on the main thread runs inline (what a C application
 * does); one from anywhere else queues the delivery and waits up to two
 * seconds for it, after which it simply runs late. No JSValue is touched
 * here: the handler is read on the main thread. */
static void elem_signal_marshal(GClosure *closure, GValue *ret,
                                guint n_params, const GValue *params,
                                gpointer hint, gpointer md)
{
    ElemSub  *sub = closure->data;
    ElemCall *call;
    bool      on_main;

    (void)ret; (void)hint; (void)md;
    /* The emitter, plus none to eight. **None is a signal too**: `decodebin`'s
     * `no-more-pads` carries nothing but the emitter, and a floor of two
     * dropped it silently -- subscribed, and never called. */
    if (n_params < 1 || n_params > 9)
        return;
    /* `sub` is alive -- the closure holds a reference -- but it may be
     * detached by now: checked, and the delivery's own reference taken, in
     * one step under the lock the detach takes. */
    g_mutex_lock(&media_sig_mutex);
    if (!sub->elem) {
        g_mutex_unlock(&media_sig_mutex);
        return;
    }
    sub->refs++;
    g_mutex_unlock(&media_sig_mutex);

    call = g_new0(ElemCall, 1);
    call->sub  = sub;
    call->n    = n_params - 1;
    call->refs = 1;
    g_mutex_init(&call->mutex);
    g_cond_init(&call->cond);

    for (guint i = 1; i < n_params; i++) {
        const GValue *v = &params[i];
        ElemCallArg  *a = &call->args[i - 1];
        GType         t = G_VALUE_TYPE(v);

        a->type = t;
        if (t == G_TYPE_BOOLEAN)
            a->v.b = g_value_get_boolean(v);
        else if (t == G_TYPE_INT)
            a->v.i = g_value_get_int(v);
        else if (t == G_TYPE_UINT)
            a->v.u = g_value_get_uint(v);
        else if (t == G_TYPE_INT64)
            a->v.i64 = g_value_get_int64(v);
        else if (t == G_TYPE_UINT64)
            a->v.u64 = g_value_get_uint64(v);
        else if (t == G_TYPE_FLOAT)
            a->v.f = g_value_get_float(v);
        else if (t == G_TYPE_DOUBLE)
            a->v.d = g_value_get_double(v);
        else if (t == G_TYPE_STRING)
            a->v.s = g_value_dup_string(v);
        else if (t == GST_TYPE_PAD || t == GST_TYPE_ELEMENT)
            a->v.obj = g_value_dup_object(v);
        else if (t == GST_TYPE_CAPS) {
            GstCaps *caps = g_value_get_boxed(v);

            a->v.caps = caps ? gst_caps_ref(caps) : NULL;
        } else
            a->type = G_TYPE_NONE;   /* validated away at subscribe */
    }

    on_main = media_main_thread && g_thread_self() == media_main_thread;
    if (on_main && !media_no_inline) {
        elem_call_invoke(call);
        elem_call_unref(call);
        return;
    }

    /* The source is built detached, published, and attached last; after the
     * attach the delivery may run at any moment, and this thread only waits
     * for it and lets go. */
    call->refs++;
    g_mutex_lock(&media_sig_mutex);
    media_calls = g_list_prepend(media_calls, call);
    g_mutex_unlock(&media_sig_mutex);

    call->source = g_idle_source_new();
    g_source_set_priority(call->source, G_PRIORITY_DEFAULT);
    g_source_set_callback(call->source, elem_call_run, call, NULL);
    g_source_attach(call->source, NULL);

    /* On the main thread (inside a teardown) there is no one else to run
     * the delivery: it runs from the idle, and this lets go now. */
    if (on_main) {
        elem_call_unref(call);
        return;
    }
    g_mutex_lock(&call->mutex);
    while (!call->done) {
        if (!g_cond_wait_until(&call->cond, &call->mutex,
                               g_get_monotonic_time() + 2 * G_USEC_PER_SEC))
            break;      /* the loop is busy: the delivery runs when it can */
    }
    g_mutex_unlock(&call->mutex);
    elem_call_unref(call);      /* the emitter's; the source's keeps it */
}

static void elem_call_free(ElemCall *call)
{
    for (guint i = 0; i < call->n; i++) {
        ElemCallArg *a = &call->args[i];

        if (a->type == G_TYPE_STRING) {
            g_free(a->v.s);
        } else if (a->type == GST_TYPE_PAD || a->type == GST_TYPE_ELEMENT) {
            if (a->v.obj)
                gst_object_unref(a->v.obj);
        } else if (a->type == GST_TYPE_CAPS) {
            if (a->v.caps)
                gst_caps_unref(a->v.caps);
        }
    }
    if (call->source) {
        g_source_destroy(call->source);
        g_source_unref(call->source);
    }
    g_mutex_clear(&call->mutex);
    g_cond_clear(&call->cond);
    elem_sub_unref(call->sub);
    g_free(call);
}

static void elem_call_unref(ElemCall *call)
{
    int left;

    g_mutex_lock(&call->mutex);
    left = --call->refs;
    g_mutex_unlock(&call->mutex);
    if (left <= 0)
        elem_call_free(call);
}

/* The JS half of a delivery. **Main thread only** -- inline when the signal
 * was emitted there, from the idle otherwise -- and the element is read
 * *before* the call and never after: a handler that drops the last reference
 * may finalise the wrapper under this very frame. */
static void elem_call_invoke(ElemCall *call)
{
    ElemSub   *sub = call->sub;
    BtaElem   *e   = sub->elem;
    JSContext *ctx = (e && !e->dead) ? e->ctx : NULL;
    JSValue    args[8];
    int        argc = 0;
    bool       ok   = false;

    if (ctx && call->n <= G_N_ELEMENTS(args) &&
        JS_IsFunction(ctx, sub->handler)) {
        ok = true;
        for (guint i = 0; i < call->n && ok; i++) {
            ElemCallArg *a = &call->args[i];

            if (a->type == G_TYPE_BOOLEAN)
                args[i] = JS_NewBool(ctx, a->v.b);
            else if (a->type == G_TYPE_INT)
                args[i] = JS_NewInt32(ctx, a->v.i);
            else if (a->type == G_TYPE_UINT)
                args[i] = JS_NewUint32(ctx, a->v.u);
            else if (a->type == G_TYPE_INT64)
                args[i] = JS_NewInt64(ctx, a->v.i64);
            else if (a->type == G_TYPE_UINT64)
                args[i] = JS_NewFloat64(ctx, (double)a->v.u64);
            else if (a->type == G_TYPE_FLOAT)
                args[i] = JS_NewFloat64(ctx, a->v.f);
            else if (a->type == G_TYPE_DOUBLE)
                args[i] = JS_NewFloat64(ctx, a->v.d);
            else if (a->type == G_TYPE_STRING)
                args[i] = JS_NewString(ctx, a->v.s ? a->v.s : "");
            else if (a->type == GST_TYPE_PAD || a->type == GST_TYPE_ELEMENT) {
                /* The reference is the wrapper's from here, made or not:
                 * a wrap that fails has already let go of it. */
                GstObject *obj = a->v.obj;

                a->v.obj = NULL;
                if (!obj)
                    args[i] = JS_NULL;
                else if (a->type == GST_TYPE_PAD)
                    args[i] = pad_wrap_owned(ctx, GST_PAD(obj));
                else
                    args[i] = elem_wrap_owned(ctx, GST_ELEMENT(obj));
            } else if (a->type == GST_TYPE_CAPS) {
                gchar *text = a->v.caps ? gst_caps_to_string(a->v.caps) : NULL;

                args[i] = JS_NewString(ctx, text ? text : "");
                g_free(text);
            } else {
                args[i] = JS_UNDEFINED;
            }
            argc = i + 1;
            if (JS_IsException(args[i]))
                ok = false;
        }
    }
    if (ok) {
        JSValue fn = JS_DupValue(ctx, sub->handler);
        JSValue r  = JS_Call(ctx, fn, JS_UNDEFINED, argc, args);

        if (JS_IsException(r))
            bta_dump_error(ctx);
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, fn);
        bta_drain_jobs(JS_GetRuntime(ctx));
    }
    for (int i = 0; i < argc; i++)
        JS_FreeValue(ctx, args[i]);
}

/* The queued delivery, on the main loop. */
static gboolean elem_call_run(gpointer data)
{
    ElemCall *call = data;

    g_mutex_lock(&media_sig_mutex);
    media_calls = g_list_remove(media_calls, call);
    g_mutex_unlock(&media_sig_mutex);

    elem_call_invoke(call);

    g_mutex_lock(&call->mutex);
    call->done = true;
    g_cond_signal(&call->cond);
    g_mutex_unlock(&call->mutex);
    elem_call_unref(call);      /* the source's reference */
    return G_SOURCE_REMOVE;
}

/* Every delivery still armed, dropped: the console cleanup runs before the
 * context goes, and from here on no source may touch a JSValue. An emitter
 * still waiting is woken and lets go of its own reference afterwards. */
static void media_calls_cleanup(void)
{
    GList *calls;

    g_mutex_lock(&media_sig_mutex);
    calls       = media_calls;
    media_calls = NULL;
    g_mutex_unlock(&media_sig_mutex);

    for (GList *l = calls; l; l = l->next) {
        ElemCall *call = l->data;

        g_mutex_lock(&call->mutex);
        call->done = true;
        g_cond_signal(&call->cond);
        g_mutex_unlock(&call->mutex);
        if (call->source)
            g_source_destroy(call->source);
        elem_call_unref(call);
    }
    g_list_free(calls);

    /* Empty by now -- every element and bus has been torn down and left --
     * and the table itself is process-lifetime until here. */
    if (media_watches) {
        g_hash_table_destroy(media_watches);
        media_watches = NULL;
    }
}

/* ------------------------------------------------------------- the bus */

static void bus_call(BtaBus *b, JSValue fn, int argc, JSValueConst *argv)
{
    JSContext *ctx = b->ctx;

    if (b->dead || !ctx || !JS_IsFunction(ctx, fn))
        return;

    JSValue held = JS_DupValue(ctx, fn);
    JSValue r    = JS_Call(ctx, held, JS_UNDEFINED, argc, argv);

    if (JS_IsException(r))
        bta_dump_error(ctx);
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, held);
    bta_drain_jobs(JS_GetRuntime(ctx));
}

/* One field of an `element` message's structure, in the spellings this
 * surface carries; anything else answers `undefined` and the field stays out
 * of the object rather than being guessed at. `rms`, `peak` and `decay` are
 * one number per channel, so arrays of numbers count as carried. */
static JSValue bus_field(JSContext *ctx, const GValue *v)
{
    GType t = G_VALUE_TYPE(v);

    if (t == G_TYPE_BOOLEAN)
        return JS_NewBool(ctx, g_value_get_boolean(v));
    if (t == G_TYPE_INT)
        return JS_NewInt32(ctx, g_value_get_int(v));
    if (t == G_TYPE_UINT)
        return JS_NewUint32(ctx, g_value_get_uint(v));
    if (t == G_TYPE_INT64)
        return JS_NewInt64(ctx, g_value_get_int64(v));
    if (t == G_TYPE_UINT64)
        return JS_NewFloat64(ctx, (double) g_value_get_uint64(v));
    if (t == G_TYPE_FLOAT)
        return JS_NewFloat64(ctx, g_value_get_float(v));
    if (t == G_TYPE_DOUBLE)
        return JS_NewFloat64(ctx, g_value_get_double(v));
    if (t == G_TYPE_STRING) {
        const gchar *s = g_value_get_string(v);

        return JS_NewString(ctx, s ? s : "");
    }
    /* `rms`, `peak` and `decay` are a `GValueArray` — glib's deprecated
     * spelling, and the one GStreamer carries; the guard keeps the build
     * silent about it -- with the function and not `G_TYPE_VALUE_ARRAY`,
     * whose deprecation is a pragma message clang prints past the guard. */
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    if (t == g_value_array_get_type()) {
        GValueArray *arr = g_value_get_boxed(v);
        JSValue      out;

        if (!arr)
            return JS_UNDEFINED;
        out = JS_NewArray(ctx);
        for (guint i = 0; i < arr->n_values; i++) {
            const GValue *el = &arr->values[i];
            GType         et = G_VALUE_TYPE(el);
            double        d;

            if (et == G_TYPE_DOUBLE)
                d = g_value_get_double(el);
            else if (et == G_TYPE_FLOAT)
                d = g_value_get_float(el);
            else if (et == G_TYPE_INT)
                d = g_value_get_int(el);
            else if (et == G_TYPE_UINT)
                d = g_value_get_uint(el);
            else {
                JS_FreeValue(ctx, out);
                return JS_UNDEFINED;
            }
            JS_SetPropertyUint32(ctx, out, i, JS_NewFloat64(ctx, d));
        }
        return out;
    }
    G_GNUC_END_IGNORE_DEPRECATIONS
    return JS_UNDEFINED;
}

/* A message's structure as one object: the shape `level` arrives in --
 * `{ rms: [...], peak: [...], decay: [...], endtime: … }`. */
static JSValue bus_element_fields(JSContext *ctx, const GstStructure *s)
{
    JSValue out = JS_NewObject(ctx);
    gint    n   = gst_structure_n_fields(s);

    for (gint i = 0; i < n; i++) {
        const char   *name = gst_structure_nth_field_name(s, i);
        const GValue *v    = gst_structure_get_value(s, name);
        JSValue       f;

        if (!v)
            continue;
        f = bus_field(ctx, v);
        if (!JS_IsUndefined(f))
            JS_SetPropertyStr(ctx, out, name, f);
    }
    return out;
}

/* One bus message onto one Bus wrapper's handlers. Called from the shared
 * watch (`media_watch_cb`), which has already done the accounting; `b` may
 * be finalised by its own handler, so nothing here touches it after
 * `bus_call`. */
/* A tag list as JS (the Probe.Media section, below). */
static JSValue media_tags_object(JSContext *ctx, const GstTagList *list);

static void bus_dispatch(BtaBus *b, GstMessage *msg)
{
    JSContext *ctx = b->ctx;
    JSValue    argv[3];
    int        idx = -1;
    int        argc = 0;

    if (b->dead || !ctx)
        return;

    switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_ERROR:
    case GST_MESSAGE_WARNING:
    case GST_MESSAGE_INFO: {
        GError *err = NULL;
        gchar  *dbg = NULL;
        gchar  *text;

        if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR) {
            idx = 0;
            gst_message_parse_error(msg, &err, &dbg);
        } else if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_WARNING) {
            idx = 1;
            gst_message_parse_warning(msg, &err, &dbg);
        } else {
            idx = 2;
            gst_message_parse_info(msg, &err, &dbg);
        }
        text   = g_strdup_printf("%s: %s", GST_OBJECT_NAME(GST_MESSAGE_SRC(msg)),
                                 err ? media_error_text(err) : "unknown");
        argv[0] = JS_NewString(ctx, text);
        argv[1] = JS_NewString(ctx, media_kind_for(err));
        argc    = 2;
        if (dbg)
            bta_log_debug(ctx, dbg);
        g_free(text);
        g_clear_error(&err);
        g_free(dbg);
        break;
    }
    case GST_MESSAGE_EOS:
        idx = 3;
        break;
    case GST_MESSAGE_BUFFERING: {
        gint percent = 0;

        idx = 4;
        gst_message_parse_buffering(msg, &percent);
        argv[0] = JS_NewInt32(ctx, percent);
        argc    = 1;
        break;
    }
    case GST_MESSAGE_STATE_CHANGED: {
        GstState new_state = GST_STATE_NULL;

        idx = 5;
        gst_message_parse_state_changed(msg, NULL, &new_state, NULL);
        argv[0] = JS_NewString(ctx, GST_OBJECT_NAME(GST_MESSAGE_SRC(msg)));
        argv[1] = JS_NewString(ctx, MEDIA_STATES[(int)new_state]);
        argc    = 2;
        break;
    }
    case GST_MESSAGE_CLOCK_LOST:
        idx = 6;
        break;
    case GST_MESSAGE_ASYNC_DONE:
        idx = 7;
        break;
    case GST_MESSAGE_ELEMENT: {
        /* A plugin's own message. `level` posts one per interval, and a
         * meter is arithmetic on its `peak`. */
        const GstStructure *s = gst_message_get_structure(msg);
        const gchar        *name;

        if (!s)
            return;
        idx     = 8;
        name    = gst_structure_get_name(s);
        argv[0] = JS_NewString(ctx, name ? name : "");
        argv[1] = bus_element_fields(ctx, s);
        argc    = 2;
        break;
    }
    case GST_MESSAGE_TAG: {
        /* The tags an element found, by GStreamer's names: `Probe.Media`'s
         * conversion, so the two never answer one file two ways. */
        GstTagList *tags = NULL;

        gst_message_parse_tag(msg, &tags);
        if (!tags)
            return;
        idx     = 9;
        argv[0] = JS_NewString(ctx, GST_MESSAGE_SRC(msg)
                                    ? GST_OBJECT_NAME(GST_MESSAGE_SRC(msg)) : "");
        argv[1] = media_tags_object(ctx, tags);
        argv[2] = JS_NewString(ctx, gst_tag_list_get_scope(tags) == GST_TAG_SCOPE_GLOBAL
                                    ? "Global" : "Stream");
        argc    = 3;
        gst_tag_list_unref(tags);
        break;
    }
    default:
        return;
    }

    if (JS_IsFunction(ctx, b->handlers[idx]))
        bus_call(b, b->handlers[idx], argc, argv);

    /* `bus_call` may have finalised `b`: only the context is touched here. */
    for (int i = 0; i < argc; i++)
        JS_FreeValue(ctx, argv[i]);
}

static void bus_sync(JSContext *ctx, BtaBus *b, JSValueConst this_val)
{
    bool any = false;

    for (guint i = 0; i < G_N_ELEMENTS(MEDIA_BUS_TYPES); i++) {
        if (JS_IsFunction(ctx, b->handlers[i]))
            any = true;
    }
    if (any) {
        if (!b->claim)
            media_claim_make(ctx, &b->claim, media_owner_for(b->pipeline),
                             this_val);
        bus_watch_join(b);
        return;
    }
    bus_watch_leave(b);
    /* The claim on its own object goes last: releasing it may finalise `b`,
     * and then nothing here may touch it. */
    media_claim_drop(&b->claim);
}

static JSValue bus_on(JSContext *ctx, JSValueConst this_val, int argc,
                      JSValueConst *argv)
{
    BtaBus     *b = bus_this(ctx, this_val);
    const char *name;
    JSValue     ret;
    int         idx = -1;

    if (!b)
        return JS_EXCEPTION;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "On expects (type, handler)");
    name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;
    for (guint i = 0; i < G_N_ELEMENTS(MEDIA_BUS_TYPES); i++) {
        if (!strcmp(name, MEDIA_BUS_TYPES[i]))
            idx = (int)i;
    }
    if (idx < 0) {
        JSValue r = JS_ThrowRangeError(ctx,
            "On: '%s' is not a bus message -- there are error, warning, info, "
            "eos, buffering, state-changed, clock-lost, async-done and "
            "element", name);

        JS_FreeCString(ctx, name);
        return r;
    }
    JS_FreeCString(ctx, name);

    if (JS_IsNull(argv[1]) || JS_IsUndefined(argv[1])) {
        JS_FreeValue(ctx, b->handlers[idx]);
        b->handlers[idx] = JS_UNDEFINED;
    } else if (!JS_IsFunction(ctx, argv[1])) {
        return JS_ThrowTypeError(ctx,
            "the %s handler must be a function or null", MEDIA_BUS_TYPES[idx]);
    } else {
        JS_FreeValue(ctx, b->handlers[idx]);
        b->handlers[idx] = JS_DupValue(ctx, argv[1]);
    }
    ret = JS_DupValue(ctx, this_val);
    bus_sync(ctx, b, this_val);   /* the last line: it may finalise b */
    return ret;
}

/* ------------------------------------------------------------- teardown */

static void elem_teardown(BtaElem *e)
{
    if (!e || e->dead)
        return;
    e->dead      = true;
    e->hold_play = false;
    elements_live = g_list_remove(elements_live, e);

    /* Out of the bus's accounting first (it walks its own list on the main
     * loop, and this very element may have been in it), then the signals. */
    elem_watch_leave(e);
    elem_signals_destroy(e);

    if (e->element) {
        /* Signals this raises on the main thread are queued, not delivered:
         * this may be a finaliser (media_no_inline). */
        media_no_inline++;
        if (e->asked) {
            /* The state change is async, and the unref must wait for it --
             * engine_teardown's measurement, same cap. A wrapper that was
             * never asked a state just unrefs. */
            gst_element_set_state(e->element, GST_STATE_NULL);
            gst_element_get_state(e->element, NULL, NULL, 2 * GST_SECOND);
        }
        gst_object_unref(e->element);
        e->element = NULL;
        media_no_inline--;
    }
    e->ctx = NULL;
    /* The keepalive is deliberately *not* released here: cleanup runs while
     * the context is alive and drops it from outside the walk; the finaliser
     * cannot release it (it points at the object being finalised). */
}

static void pad_teardown(BtaPad *p)
{
    if (!p || p->dead)
        return;
    p->dead = true;
    if (p->pad) {
        gst_object_unref(p->pad);
        p->pad = NULL;
    }
    p->ctx = NULL;
}

static void bus_teardown(BtaBus *b)
{
    if (!b || b->dead)
        return;
    b->dead = true;
    buses_live = g_list_remove(buses_live, b);
    bus_watch_leave(b);
    if (b->bus) {
        gst_object_unref(b->bus);
        b->bus = NULL;
    }
    if (b->pipeline) {
        media_no_inline++;      /* it may be the pipeline's last reference */
        gst_object_unref(b->pipeline);
        b->pipeline = NULL;
        media_no_inline--;
    }
    b->ctx = NULL;
}

/* ================================================================ devices
 *
 * `Media.Devices` is a GstDeviceMonitor asked once and let go. **Started,
 * not only probed**: `gst_device_monitor_get_devices` on a monitor that was
 * never started probes every provider and answers each device once per
 * provider -- measured on a desk with PipeWire, the camera came back twice
 * (`pipewiresrc` and `v4l2src`) and the microphones four times (PipeWire,
 * PulseAudio, ALSA): 13 sources where the desktop has 3. A started monitor
 * applies the providers' `hidden-providers` (PipeWire hides the others) and
 * answers 1 and 3. Starting costs what probing does: 16 to 105 ms for one
 * class, 213 with no filter.
 */

static JSValue device_wrap_owned(JSContext *ctx, GstDevice *device)
{
    JSValue proto = JS_GetClassProto(ctx, device_class_id);
    JSValue obj   = JS_NewObjectProtoClass(ctx, proto, device_class_id);

    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj)) {
        gst_object_unref(device);
        return obj;
    }

    BtaDevice *d = g_new0(BtaDevice, 1);

    d->device = device;
    JS_SetOpaque(obj, d);
    return obj;
}

static JSValue media_devices(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv)
{
    char             *klass = NULL;
    GstDeviceMonitor *mon;
    GList            *found;
    gboolean          started;
    JSValue           out;
    uint32_t          i = 0;

    (void)this_val;
    if (argc > 0 && !JS_IsUndefined(argv[0]) && !JS_IsNull(argv[0])) {
        const char *s;

        if (!JS_IsString(argv[0]))
            return JS_ThrowTypeError(ctx,
                "Devices: the class is text, like \"Video/Source\"");
        s = JS_ToCString(ctx, argv[0]);
        if (!s)
            return JS_EXCEPTION;
        klass = g_strdup(s);
        JS_FreeCString(ctx, s);
    }

    if (!gst_is_initialized())
        gst_init(NULL, NULL);

    mon = gst_device_monitor_new();
    /* No class is the three a person picks from, and not every class: with
     * no filter PipeWire also answers each application's open stream
     * (`Stream/Output/Audio`, named `unknown` more often than not), which
     * nobody chooses from a list. An empty string is the same as none. */
    if (klass && *klass) {
        gst_device_monitor_add_filter(mon, klass, NULL);
    } else {
        gst_device_monitor_add_filter(mon, "Video/Source", NULL);
        gst_device_monitor_add_filter(mon, "Audio/Source", NULL);
        gst_device_monitor_add_filter(mon, "Audio/Sink", NULL);
    }
    started = gst_device_monitor_start(mon);
    found   = gst_device_monitor_get_devices(mon);
    if (started)
        gst_device_monitor_stop(mon);
    gst_object_unref(mon);
    g_free(klass);

    out = JS_NewArray(ctx);
    for (GList *l = found; l; l = l->next) {
        JSValue dev = device_wrap_owned(ctx, l->data);   /* takes the ref */

        l->data = NULL;
        if (JS_IsException(dev)) {
            JS_FreeValue(ctx, out);
            out = JS_EXCEPTION;
            /* The rest still hold their references. */
            for (GList *r = l->next; r; r = r->next)
                gst_object_unref(r->data);
            break;
        }
        JS_SetPropertyUint32(ctx, out, i++, dev);
    }
    g_list_free(found);
    return out;
}

static BtaDevice *device_this(JSContext *ctx, JSValueConst this_val)
{
    BtaDevice *d = JS_GetOpaque(this_val, device_class_id);

    if (!d || !d->device) {
        JS_ThrowTypeError(ctx, "not a Device");
        return NULL;
    }
    return d;
}

static JSValue device_get_name(JSContext *ctx, JSValueConst this_val)
{
    BtaDevice *d = device_this(ctx, this_val);
    gchar     *s;
    JSValue    r;

    if (!d)
        return JS_EXCEPTION;
    s = gst_device_get_display_name(d->device);
    r = JS_NewString(ctx, s ? s : "");
    g_free(s);
    return r;
}

static JSValue device_get_class(JSContext *ctx, JSValueConst this_val)
{
    BtaDevice *d = device_this(ctx, this_val);
    gchar     *s;
    JSValue    r;

    if (!d)
        return JS_EXCEPTION;
    s = gst_device_get_device_class(d->device);
    r = JS_NewString(ctx, s ? s : "");
    g_free(s);
    return r;
}

/* One field of a mode: what `bus_field` carries, plus the two shapes caps
 * are made of -- a fraction (a frame rate) as its number, and a list as an
 * array of what it lists. A range, or a list holding one, is left out: it is
 * not a mode but a family of them, and guessing a point in it is the
 * program's business. */
static JSValue mode_field(JSContext *ctx, const GValue *v)
{
    GType t = G_VALUE_TYPE(v);

    if (t == GST_TYPE_FRACTION) {
        int d = gst_value_get_fraction_denominator(v);

        return d ? JS_NewFloat64(ctx, (double)gst_value_get_fraction_numerator(v) / d)
                 : JS_UNDEFINED;
    }
    if (t == GST_TYPE_LIST) {
        guint   n   = gst_value_list_get_size(v);
        JSValue arr = JS_NewArray(ctx);

        for (guint i = 0; i < n; i++) {
            JSValue el = mode_field(ctx, gst_value_list_get_value(v, i));

            if (JS_IsUndefined(el)) {
                JS_FreeValue(ctx, arr);
                return JS_UNDEFINED;
            }
            JS_SetPropertyUint32(ctx, arr, i, el);
        }
        return arr;
    }
    return bus_field(ctx, v);
}

static JSValue device_get_modes(JSContext *ctx, JSValueConst this_val)
{
    BtaDevice *d = device_this(ctx, this_val);
    GstCaps   *caps;
    JSValue    out;

    if (!d)
        return JS_EXCEPTION;
    out  = JS_NewArray(ctx);
    caps = gst_device_get_caps(d->device);
    if (!caps)
        return out;
    for (guint i = 0; i < gst_caps_get_size(caps); i++) {
        const GstStructure *s    = gst_caps_get_structure(caps, i);
        JSValue             mode = JS_NewObject(ctx);
        gchar              *text = gst_structure_to_string(s);
        gsize               tl   = strlen(text);

        /* GStreamer 1.20+ ends a structure's text with `;`, which is a
         * separator between structures and not part of one mode. */
        if (tl && text[tl - 1] == ';')
            text[tl - 1] = '\0';

        JS_SetPropertyStr(ctx, mode, "Type", JS_NewString(ctx, gst_structure_get_name(s)));
        for (gint f = 0; f < gst_structure_n_fields(s); f++) {
            const char   *name = gst_structure_nth_field_name(s, f);
            const GValue *v    = gst_structure_get_value(s, name);
            JSValue       val  = v ? mode_field(ctx, v) : JS_UNDEFINED;

            if (!JS_IsUndefined(val))
                JS_SetPropertyStr(ctx, mode, name, val);
        }
        JS_SetPropertyStr(ctx, mode, "Caps", JS_NewString(ctx, text));
        g_free(text);
        JS_SetPropertyUint32(ctx, out, i, mode);
    }
    gst_caps_unref(caps);
    return out;
}

static JSValue device_get_properties(JSContext *ctx, JSValueConst this_val)
{
    BtaDevice    *d = device_this(ctx, this_val);
    GstStructure *props;
    JSValue       r;

    if (!d)
        return JS_EXCEPTION;
    props = gst_device_get_properties(d->device);
    if (!props)
        return JS_NewObject(ctx);
    r = bus_element_fields(ctx, props);
    gst_structure_free(props);
    return r;
}

static JSValue device_element(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv)
{
    BtaDevice  *d = device_this(ctx, this_val);
    GstElement *el;

    (void)argc; (void)argv;
    if (!d)
        return JS_EXCEPTION;
    el = gst_device_create_element(d->device, NULL);
    if (!el) {
        gchar  *name = gst_device_get_display_name(d->device);
        JSValue r    = bta_throw_text(ctx, "Element: no element could be made "
                                           "for the device '%s'", name ? name : "");

        g_free(name);
        return r;
    }
    return elem_wrap_owned(ctx, gst_object_ref_sink(el));
}

/* ================================================================ Probe.Media
 *
 * What a file is, the way `ffprobe` answers it, out of GStreamer core alone:
 * `filesrc ! parsebin`, a `queue ! fakesink` on every stream it
 * exposes, and PAUSED. `parsebin` (plugins-base, 1.10) stops at the parsers,
 * so each pad's caps name the codec and carry the channels, the rate and the
 * picture size, without one frame decoded. The tags arrive on the bus before
 * the preroll completes; the length and seekability are queries after it.
 *
 * **Not GstDiscoverer**, which answers the same and more, because it lives in
 * `gstreamer-pbutils`: this file builds against gstreamer-1.0 and nothing
 * else (the head of the file says why), and the codec's name is a short table
 * here instead of `gst_pb_utils_get_codec_description`. A caps this table does
 * not name answers its caps name, and `Caps` is always there.
 *
 * It blocks the calling thread for as long as the preroll takes -- tens of
 * milliseconds for a local file -- with a ceiling, like `Exec.Wait`: a verb
 * that answers a value has no other shape, and the streaming threads do the
 * work while this one waits on the bus.
 */
#define PROBE_TIMEOUT_S 10

typedef struct {
    GMutex      lock;
    GstElement *pipe;
    GPtrArray  *pads;   /* GstPad*, one per exposed stream, referenced */
} ProbeRun;

/* What the file is wrapped in: the caps of the `typefind` inside `parsebin`,
 * after the preroll, or NULL. **Not a `typefind` of our own before it**,
 * which was tried and never answers: `parsebin` pulls through it to its own,
 * and an element pulled through is a proxy that never looks at the data --
 * no `have-type`, no `caps`, for every file. */
static GstCaps *probe_found_type(GstElement *pipe)
{
    GstIterator *it    = gst_bin_iterate_recurse(GST_BIN(pipe));
    GValue       item  = G_VALUE_INIT;
    GstCaps     *found = NULL;
    bool         done  = false;

    while (!done && !found) {
        switch (gst_iterator_next(it, &item)) {
        case GST_ITERATOR_OK: {
            GstElement        *e = g_value_get_object(&item);
            GstElementFactory *f = gst_element_get_factory(e);

            if (f && !strcmp(GST_OBJECT_NAME(f), "typefind"))
                g_object_get(e, "caps", &found, NULL);
            g_value_reset(&item);
            break;
        }
        case GST_ITERATOR_RESYNC:
            gst_iterator_resync(it);
            break;
        default:
            done = true;
            break;
        }
    }
    g_value_unset(&item);
    gst_iterator_free(it);
    return found;
}

/* From a streaming thread: no JS here, only the graph and the list. Each
 * stream gets a `queue` before its `fakesink`, **or a file with two streams
 * never prerolls**: a demuxer pushes on one thread, the first sink to get a
 * buffer holds it in PAUSED, and the push blocks there while the other sink
 * waits for one -- measured, a WebM with sound and picture timed out at 10 s
 * every time, and a file with one stream never did. The pad is kept rather
 * than its caps: at this moment they are not negotiated yet (an MP3's said
 * `layer=[1,3]` and no channels), and after the preroll they are. */
static void probe_pad_added(GstElement *bin, GstPad *pad, gpointer data)
{
    ProbeRun   *run   = data;
    GstElement *queue = gst_element_factory_make("queue", NULL);
    GstElement *sink  = gst_element_factory_make("fakesink", NULL);
    GstPad     *in;

    (void)bin;
    if (!queue || !sink) {
        if (queue)
            gst_object_unref(queue);
        if (sink)
            gst_object_unref(sink);
        return;
    }
    gst_bin_add_many(GST_BIN(run->pipe), queue, sink, NULL);
    gst_element_link(queue, sink);
    gst_element_sync_state_with_parent(sink);
    gst_element_sync_state_with_parent(queue);
    in = gst_element_get_static_pad(queue, "sink");
    gst_pad_link(pad, in);
    gst_object_unref(in);

    g_mutex_lock(&run->lock);
    g_ptr_array_add(run->pads, gst_object_ref(pad));
    g_mutex_unlock(&run->lock);
}

/* What the file is wrapped in, from what typefind found: the format's own
 * name and not GStreamer's `container-format` tag, which is a translated
 * description -- "Etiqueta ID3" under a Spanish desktop -- and so nothing a
 * program can compare. A bare stream (FLAC, an MP3 behind its ID3 tag) is
 * `null`, and a type this table does not name answers the type. */
static const char *probe_container(const GstCaps *caps)
{
    static const struct { const char *caps, *name; } names[] = {
        { "application/ogg",   "Ogg" },      { "audio/ogg",        "Ogg" },
        { "video/ogg",         "Ogg" },      { "video/x-matroska", "Matroska" },
        { "video/webm",        "WebM" },     { "audio/webm",       "WebM" },
        { "video/quicktime",   "MP4" },      { "audio/x-m4a",      "MP4" },
        { "video/x-msvideo",   "AVI" },      { "audio/x-wav",      "WAV" },
        { "audio/x-aiff",      "AIFF" },     { "video/x-ms-asf",   "ASF" },
        { "video/mpegts",      "MPEG-TS" },  { "video/x-flv",      "FLV" },
        { "audio/x-flac",      NULL },       { "audio/mpeg",       NULL },
        { "application/x-id3", NULL },       { "application/x-apetag", NULL },
        { "audio/x-ac3",       NULL },       { "audio/x-dts",      NULL },
    };
    const char *name;

    if (!caps || gst_caps_is_empty(caps) || gst_caps_is_any(caps))
        return NULL;
    name = gst_structure_get_name(gst_caps_get_structure(caps, 0));
    if (!strcmp(name, "video/mpeg")) {
        gboolean system = FALSE;

        gst_structure_get_boolean(gst_caps_get_structure(caps, 0), "systemstream", &system);
        return system ? "MPEG-PS" : NULL;
    }
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++)
        if (!strcmp(name, names[i].caps))
            return names[i].name;
    return name;
}

/* The codec's everyday name, for the caps a parser leaves. */
static const char *probe_codec(const GstStructure *s)
{
    static const struct { const char *caps, *name; } names[] = {
        { "audio/x-flac",   "FLAC" },     { "audio/x-vorbis", "Vorbis" },
        { "audio/x-opus",   "Opus" },     { "audio/x-raw",    "PCM" },
        { "audio/x-alac",   "ALAC" },     { "audio/x-ac3",    "AC-3" },
        { "audio/x-eac3",   "E-AC-3" },   { "audio/x-dts",    "DTS" },
        { "audio/x-wma",    "WMA" },      { "audio/x-speex",  "Speex" },
        { "audio/x-wavpack","WavPack" },  { "audio/x-true-hd","TrueHD" },
        { "video/x-h264",   "H.264" },    { "video/x-h265",   "H.265" },
        { "video/x-vp8",    "VP8" },      { "video/x-vp9",    "VP9" },
        { "video/x-av1",    "AV1" },      { "video/x-theora", "Theora" },
        { "video/x-raw",    "raw video" },{ "video/x-wmv",    "WMV" },
        { "video/x-divx",   "DivX" },     { "image/jpeg",     "Motion JPEG" },
    };
    const char *name = gst_structure_get_name(s);
    int         version = 0, layer = 0;

    if (!strcmp(name, "audio/mpeg")) {
        gst_structure_get_int(s, "mpegversion", &version);
        gst_structure_get_int(s, "layer", &layer);
        if (version == 1)
            return layer == 3 ? "MP3" : layer == 2 ? "MP2" : "MPEG audio";
        return "AAC";
    }
    if (!strcmp(name, "video/mpeg")) {
        gst_structure_get_int(s, "mpegversion", &version);
        return version == 4 ? "MPEG-4 Part 2" : version == 2 ? "MPEG-2" : "MPEG-1";
    }
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++)
        if (!strcmp(name, names[i].caps))
            return names[i].name;
    return name;
}

/* A tag's first value, as JS: text and numbers as they are, a date as ISO
 * text, a picture (`image`, `preview-image`) left out -- `JS_UNDEFINED` is
 * "skip it". */
static JSValue probe_tag_value(JSContext *ctx, const GValue *v)
{
    GType t = G_VALUE_TYPE(v);

    if (t == G_TYPE_STRING)
        return JS_NewString(ctx, g_value_get_string(v) ?: "");
    if (t == G_TYPE_BOOLEAN)
        return JS_NewBool(ctx, g_value_get_boolean(v));
    if (t == G_TYPE_INT)
        return JS_NewInt32(ctx, g_value_get_int(v));
    if (t == G_TYPE_UINT)
        return JS_NewUint32(ctx, g_value_get_uint(v));
    if (t == G_TYPE_INT64)
        return JS_NewFloat64(ctx, (double)g_value_get_int64(v));
    if (t == G_TYPE_UINT64)
        return JS_NewFloat64(ctx, (double)g_value_get_uint64(v));
    if (t == G_TYPE_DOUBLE)
        return JS_NewFloat64(ctx, g_value_get_double(v));
    if (t == G_TYPE_FLOAT)
        return JS_NewFloat64(ctx, g_value_get_float(v));
    if (t == GST_TYPE_DATE_TIME) {
        GstDateTime *dt  = g_value_get_boxed(v);
        char        *iso = dt ? gst_date_time_to_iso8601_string(dt) : NULL;
        JSValue      out = iso ? JS_NewString(ctx, iso) : JS_UNDEFINED;

        g_free(iso);
        return out;
    }
    if (t == G_TYPE_DATE) {
        GDate *d = g_value_get_boxed(v);
        char   buf[16];

        if (!d || !g_date_valid(d))
            return JS_UNDEFINED;
        g_snprintf(buf, sizeof buf, "%04u-%02u-%02u", g_date_get_year(d),
                   g_date_get_month(d), g_date_get_day(d));
        return JS_NewString(ctx, buf);
    }
    if (t == GST_TYPE_SAMPLE || t == GST_TYPE_BUFFER)
        return JS_UNDEFINED;
    if (g_value_type_transformable(t, G_TYPE_STRING)) {
        GValue  s   = G_VALUE_INIT;
        JSValue out;

        g_value_init(&s, G_TYPE_STRING);
        g_value_transform(v, &s);
        out = JS_NewString(ctx, g_value_get_string(&s) ?: "");
        g_value_unset(&s);
        return out;
    }
    return JS_UNDEFINED;
}

typedef struct {
    JSContext *ctx;
    JSValue    obj;
} ProbeTags;

/* **Not the descriptions GStreamer writes itself**: `container-format` and
 * the codec tags are pbutils' prose, translated into the desktop's language
 * ("Etiqueta ID3", "Audio PCM sin comprimir de 16 bits"), which no program
 * can compare. What they describe is `Container` and each stream's `Codec`. */
static void probe_tag_each(const GstTagList *list, const char *tag, gpointer data)
{
    static const char *const described[] = {
        GST_TAG_CONTAINER_FORMAT, GST_TAG_AUDIO_CODEC, GST_TAG_VIDEO_CODEC,
        GST_TAG_SUBTITLE_CODEC, GST_TAG_CODEC,
    };
    ProbeTags    *pt = data;
    const GValue *v;
    JSValue       js;

    for (size_t i = 0; i < G_N_ELEMENTS(described); i++)
        if (!strcmp(tag, described[i]))
            return;
    v  = gst_tag_list_get_value_index(list, tag, 0);
    js = v ? probe_tag_value(pt->ctx, v) : JS_UNDEFINED;
    if (!JS_IsUndefined(js))
        JS_SetPropertyStr(pt->ctx, pt->obj, tag, js);
}

/* Every tag of a list as one JS object, as probe_tag_each keeps them: what
 * `Probe.Media`'s `Tags` and the bus's `tag` message both answer. */
static JSValue media_tags_object(JSContext *ctx, const GstTagList *list)
{
    JSValue   all = JS_NewObject(ctx);
    ProbeTags pt  = { ctx, all };

    gst_tag_list_foreach(list, probe_tag_each, &pt);
    return all;
}

static JSValue probe_tag_text(JSContext *ctx, const GstTagList *tags, const char *tag)
{
    char   *s   = NULL;
    JSValue out;

    gst_tag_list_get_string(tags, tag, &s);
    out = JS_NewString(ctx, s ? s : "");
    g_free(s);
    return out;
}

/* Every tag message on the bus, into the file's list or the streams', by the
 * scope the list declares: **a track's name is not the file's title** -- a
 * WebM's sound track is called "Audio", and promoted to the file it made every
 * video's `Title` "Audio". The first value of a tag wins. */
static void probe_take_tags(GstMessage *msg, GstTagList *global, GstTagList *stream)
{
    GstTagList *t = NULL;

    gst_message_parse_tag(msg, &t);
    gst_tag_list_insert(gst_tag_list_get_scope(t) == GST_TAG_SCOPE_GLOBAL
                        ? global : stream, t, GST_TAG_MERGE_KEEP);
    gst_tag_list_unref(t);
}

/* One stream's row, out of the caps its pad carries after the preroll; NULL
 * for a stream that is neither sound nor picture (subtitles, data). */
static JSValue probe_stream(JSContext *ctx, GstCaps *caps, bool *audio)
{
    const GstStructure *s    = gst_caps_get_structure(caps, 0);
    const char         *name = gst_structure_get_name(s);
    char               *text;
    JSValue             row;
    int                 a = 0, b = 0, n = 0, d = 1;

    *audio = g_str_has_prefix(name, "audio/");
    if (!*audio && !g_str_has_prefix(name, "video/") && !g_str_has_prefix(name, "image/"))
        return JS_NULL;

    text = gst_caps_to_string(caps);
    row  = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, row, "Codec", JS_NewString(ctx, probe_codec(s)));
    JS_SetPropertyStr(ctx, row, "Caps", JS_NewString(ctx, text));
    g_free(text);
    if (*audio) {
        gst_structure_get_int(s, "channels", &a);
        gst_structure_get_int(s, "rate", &b);
        JS_SetPropertyStr(ctx, row, "Channels", JS_NewInt32(ctx, a));
        JS_SetPropertyStr(ctx, row, "Rate", JS_NewInt32(ctx, b));
    } else {
        gst_structure_get_int(s, "width", &a);
        gst_structure_get_int(s, "height", &b);
        if (!gst_structure_get_fraction(s, "framerate", &n, &d) || d == 0) {
            n = 0;
            d = 1;
        }
        JS_SetPropertyStr(ctx, row, "Width", JS_NewInt32(ctx, a));
        JS_SetPropertyStr(ctx, row, "Height", JS_NewInt32(ctx, b));
        JS_SetPropertyStr(ctx, row, "Rate", JS_NewFloat64(ctx, (double)n / d));
    }
    return row;
}

/* The cover: the picture the file marks as its front cover, else the first
 * it carries, else its preview image; NULL for none. A sample's `image-type`
 * is `GstTagImageType`, which is gst-plugins-base's tag library and not linked
 * here, so it is read as the plain enum it is: 1 is the front cover in that
 * enum (and APIC type 3 in ID3, which id3demux maps to it). */
static GstSample *probe_cover(const GstTagList *tags)
{
    GstSample *best = NULL;
    guint      n    = gst_tag_list_get_tag_size(tags, GST_TAG_IMAGE);

    for (guint i = 0; i < n; i++) {
        GstSample          *s = NULL;
        const GstStructure *info;
        const GValue       *v;
        bool                front;

        if (!gst_tag_list_get_sample_index(tags, GST_TAG_IMAGE, i, &s) || !s)
            continue;
        info  = gst_sample_get_info(s);
        v     = info ? gst_structure_get_value(info, "image-type") : NULL;
        front = v && G_VALUE_HOLDS_ENUM(v) && g_value_get_enum(v) == 1;
        if (front || !best) {
            if (best)
                gst_sample_unref(best);
            best = s;
            if (front)
                break;
        } else {
            gst_sample_unref(s);
        }
    }
    if (!best)
        gst_tag_list_get_sample(tags, GST_TAG_PREVIEW_IMAGE, &best);
    return best;
}

/* `Cover` as `Bytes` -- what `Bitmap.FromBytes` decodes, so a `Picture`
 * shows it with one line -- and `CoverType` its MIME type; `null` and `""`
 * for a file with none. */
static void probe_set_cover(JSContext *ctx, JSValue out, const GstTagList *tags)
{
    GstSample  *cover = probe_cover(tags);
    GstBuffer  *buf   = cover ? gst_sample_get_buffer(cover) : NULL;
    GstCaps    *caps  = cover ? gst_sample_get_caps(cover) : NULL;
    GstMapInfo  map;
    JSValue     data  = JS_NULL;
    const char *type  = "";

    if (buf && gst_buffer_map(buf, &map, GST_MAP_READ)) {
        data = bta_bytes_new(ctx, map.data, map.size);
        gst_buffer_unmap(buf, &map);
        if (caps && !gst_caps_is_empty(caps))
            type = gst_structure_get_name(gst_caps_get_structure(caps, 0));
    }
    JS_SetPropertyStr(ctx, out, "Cover", data);
    JS_SetPropertyStr(ctx, out, "CoverType", JS_NewString(ctx, type));
    if (cover)
        gst_sample_unref(cover);   /* `type` was copied into the string above */
}

/* The answer, once the preroll is done: everything is read off the stopped
 * graph, none of it from JS. `tags` is the file's, with a lone stream's
 * merged in by the caller. */
static JSValue probe_answer(JSContext *ctx, ProbeRun *run, GstTagList *tags,
                            const char *path)
{
    gint64      ns = -1;
    double      duration;
    gboolean    seekable = FALSE;
    guint       bitrate = 0;
    GstQuery   *q = gst_query_new_seeking(GST_FORMAT_TIME);
    GstCaps    *found;
    const char *container;
    JSValue     out, audio, video;
    uint32_t    na = 0, nv = 0;
    GStatBuf    st;
    bool        sized = g_stat(path, &st) == 0;

    if (!gst_element_query_duration(run->pipe, GST_FORMAT_TIME, &ns) || ns < 0)
        ns = -1;
    duration = ns < 0 ? -1 : (double)ns / GST_SECOND;
    if (gst_element_query(run->pipe, q))
        gst_query_parse_seeking(q, NULL, &seekable, NULL, NULL);
    gst_query_unref(q);

    if (!gst_tag_list_get_uint(tags, GST_TAG_BITRATE, &bitrate))
        gst_tag_list_get_uint(tags, GST_TAG_NOMINAL_BITRATE, &bitrate);
    if (!bitrate && duration > 0 && sized)
        bitrate = (guint)((double)st.st_size * 8 / duration);
    /* **An MP3 with no Xing header has no length until it is read through**:
     * the parser estimates one only after many frames, and the preroll is
     * one. Its size over its bitrate is the estimate `ffprobe` gives too --
     * exact for a constant bitrate, close for a variable one. */
    if (duration < 0 && bitrate && sized)
        duration = (double)st.st_size * 8 / bitrate;

    found     = probe_found_type(run->pipe);
    container = probe_container(found);

    out   = JS_NewObject(ctx);
    audio = JS_NewArray(ctx);
    video = JS_NewArray(ctx);
    JS_SetPropertyStr(ctx, out, "Duration", JS_NewFloat64(ctx, duration));
    JS_SetPropertyStr(ctx, out, "Seekable", JS_NewBool(ctx, seekable));
    JS_SetPropertyStr(ctx, out, "Bitrate", JS_NewUint32(ctx, bitrate));
    /* `container` may be the type's own name, which `found` holds: copied
     * into a JS string before it is let go. */
    JS_SetPropertyStr(ctx, out, "Container",
                      container ? JS_NewString(ctx, container) : JS_NULL);
    if (found)
        gst_caps_unref(found);
    JS_SetPropertyStr(ctx, out, "Title",  probe_tag_text(ctx, tags, GST_TAG_TITLE));
    JS_SetPropertyStr(ctx, out, "Artist", probe_tag_text(ctx, tags, GST_TAG_ARTIST));
    JS_SetPropertyStr(ctx, out, "Album",  probe_tag_text(ctx, tags, GST_TAG_ALBUM));
    probe_set_cover(ctx, out, tags);

    g_mutex_lock(&run->lock);
    for (guint i = 0; i < run->pads->len; i++) {
        GstCaps *caps = gst_pad_get_current_caps(run->pads->pdata[i]);
        bool     is_audio;
        JSValue  row;

        if (!caps)
            continue;   /* a stream that never carried anything */
        row = gst_caps_is_empty(caps) || gst_caps_is_any(caps)
            ? JS_NULL : probe_stream(ctx, caps, &is_audio);
        gst_caps_unref(caps);
        if (JS_IsNull(row))
            continue;
        if (is_audio)
            JS_SetPropertyUint32(ctx, audio, na++, row);
        else
            JS_SetPropertyUint32(ctx, video, nv++, row);
    }
    g_mutex_unlock(&run->lock);
    JS_SetPropertyStr(ctx, out, "Audio", audio);
    JS_SetPropertyStr(ctx, out, "Video", video);

    JS_SetPropertyStr(ctx, out, "Tags", media_tags_object(ctx, tags));
    return out;
}

static JSValue probe_media(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv)
{
    const char *path;
    ProbeRun    run = { 0 };
    GstElement *src, *parse;
    GstBus     *bus;
    GstTagList *tags, *stream;
    bool        ready = false, failed = false;
    gint64      deadline;
    JSValue     out = JS_NULL;

    (void)this_val;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Probe.Media expects (path)");
    path = bta_file_path(ctx, argv[0], "Probe.Media");
    if (!path)
        return JS_EXCEPTION;
    if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
        JS_FreeCString(ctx, path);
        return JS_NULL;
    }

    if (!gst_is_initialized())
        gst_init(NULL, NULL);

    src   = gst_element_factory_make("filesrc", NULL);
    parse = gst_element_factory_make("parsebin", NULL);
    if (!src || !parse) {
        if (src)
            gst_object_unref(src);
        if (parse)
            gst_object_unref(parse);
        JS_FreeCString(ctx, path);
        return JS_ThrowPlainError(ctx,
            "Probe.Media: no parsebin element -- GStreamer's base plugins "
            "(1.10 or newer) are not installed");
    }
    run.pipe = gst_pipeline_new(NULL);
    g_mutex_init(&run.lock);
    run.pads = g_ptr_array_new_with_free_func(gst_object_unref);
    g_object_set(src, "location", path, NULL);
    gst_bin_add_many(GST_BIN(run.pipe), src, parse, NULL);
    gst_element_link(src, parse);
    g_signal_connect(parse, "pad-added", G_CALLBACK(probe_pad_added), &run);

    tags   = gst_tag_list_new_empty();
    stream = gst_tag_list_new_empty();
    bus    = gst_element_get_bus(run.pipe);
    gst_element_set_state(run.pipe, GST_STATE_PAUSED);

    /* The tags come before the preroll does; the pipeline's own ASYNC_DONE
     * is the preroll, an error is "not a file this machine reads", and an
     * end of stream before either is a file with nothing in it. */
    deadline = g_get_monotonic_time() + PROBE_TIMEOUT_S * G_USEC_PER_SEC;
    while (!ready && !failed) {
        gint64      left = deadline - g_get_monotonic_time();
        GstMessage *msg;

        if (left <= 0)
            break;
        msg = gst_bus_timed_pop_filtered(bus, (GstClockTime)left * GST_USECOND,
                  GST_MESSAGE_ASYNC_DONE | GST_MESSAGE_ERROR |
                  GST_MESSAGE_TAG | GST_MESSAGE_EOS);
        if (!msg)
            break;
        if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_TAG)
            probe_take_tags(msg, tags, stream);
        else if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ASYNC_DONE)
            ready = GST_MESSAGE_SRC(msg) == GST_OBJECT(run.pipe);
        else if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_EOS)
            ready = true;
        else
            failed = true;
        gst_message_unref(msg);
    }
    /* Whatever tags were already posted, after the preroll. */
    for (GstMessage *msg; (msg = gst_bus_pop_filtered(bus, GST_MESSAGE_TAG)); ) {
        probe_take_tags(msg, tags, stream);
        gst_message_unref(msg);
    }

    if (ready && !failed) {
        /* A file with one stream is that stream: an Ogg Vorbis or a FLAC
         * keeps its title in the stream's comments, and it is the file's. */
        g_mutex_lock(&run.lock);
        bool lone = run.pads->len <= 1;
        g_mutex_unlock(&run.lock);
        if (lone)
            gst_tag_list_insert(tags, stream, GST_TAG_MERGE_KEEP);
        out = probe_answer(ctx, &run, tags, path);
    }

    /* NULL before letting go: the streaming threads stop here, and the pad
     * callback is not called again on the run that is about to go. */
    gst_element_set_state(run.pipe, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(run.pipe);
    gst_tag_list_unref(tags);
    gst_tag_list_unref(stream);
    g_ptr_array_unref(run.pads);
    g_mutex_clear(&run.lock);
    JS_FreeCString(ctx, path);
    return out;
}

#ifdef MEDIA_VIDEO
/* ================================================================= Attach
 *
 * A Video showing a sink the program built. Everything is checked before the
 * Video's own playback is touched, so a refusal leaves it playing; the
 * paintable is the one thing handed over, held by the GtkPicture -- the
 * element is not held at all, so dropping the pipeline drops nothing the
 * picture needs (the paintable keeps its last frame).
 */
static JSValue video_attach(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv)
{
    BtaWidget    *w = bta_this(ctx, this_val);
    BtaMedia     *m;
    BtaElem      *e;
    GParamSpec   *ps;
    GdkPaintable *p = NULL;

    if (!w)
        return JS_EXCEPTION;
    m = media_this(ctx, this_val);
    if (!m)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Attach expects (sink), or null to let go");

    if (JS_IsNull(argv[0]) || JS_IsUndefined(argv[0])) {
        if (m->attached) {
            gtk_picture_set_paintable(GTK_PICTURE(w->gtk), NULL);
            m->attached = false;
        }
        return JS_UNDEFINED;
    }

    e = JS_GetOpaque(argv[0], element_class_id);
    if (!e)
        return JS_ThrowTypeError(ctx,
            "Attach: the sink is an Element -- Media.Element(\"gtk4paintablesink\")");
    if (e->dead || !e->element)
        return JS_ThrowPlainError(ctx, "Attach: that element is torn down");

    ps = g_object_class_find_property(G_OBJECT_GET_CLASS(e->element), "paintable");
    if (!ps || !(ps->flags & G_PARAM_READABLE) ||
        !g_type_is_a(ps->value_type, GDK_TYPE_PAINTABLE)) {
        GstElementFactory *f = gst_element_get_factory(e->element);

        return JS_ThrowTypeError(ctx,
            "Attach: a '%s' has no picture to show -- the sink is a "
            "gtk4paintablesink", f ? GST_OBJECT_NAME(f) : GST_OBJECT_NAME(e->element));
    }
    g_object_get(e->element, "paintable", &p, NULL);
    if (!p)
        return JS_ThrowPlainError(ctx, "Attach: the sink produced no paintable");

    /* Stop's own lines: the Video's own pipeline is parked, not paused, so
     * nothing of it competes for the picture or keeps a console loop alive. */
    engine_park(m);
    m->wants     = false;
    m->at_end    = false;
    m->buffering = 100;
    gtk_picture_set_paintable(GTK_PICTURE(w->gtk), p);
    g_object_unref(p);
    m->attached = true;
    return JS_UNDEFINED;
}
#endif /* MEDIA_VIDEO */

#else /* no GStreamer at build time */

/* ========================================================= no engine here
 *
 * The verbs refuse, naming the package; the questions answer nothing. What a
 * program *sets* is kept by the shared half above, because a .form assigns
 * those properties and the designer reads them back: a runtime that cannot
 * play a clip can still be the one a form is drawn and saved in.
 */

static bool engine_start(JSContext *ctx, BtaMedia *m)
{
    (void)m;
    media_refuse(ctx);
    return false;
}

static bool engine_seek(JSContext *ctx, BtaMedia *m, double seconds)
{
    (void)m; (void)seconds;
    media_refuse(ctx);
    return false;
}

static void   engine_hold(BtaMedia *m)     { (void)m; }
static void   engine_park(BtaMedia *m)     { (void)m; }
static void   engine_uri(BtaMedia *m)      { (void)m; }
static void   engine_levels(BtaMedia *m)   { (void)m; }
static double engine_position(BtaMedia *m) { (void)m; return 0; }
static double engine_duration(BtaMedia *m) { (void)m; return -1; }
static bool   engine_seekable(BtaMedia *m) { (void)m; return false; }
static void   engine_teardown(BtaMedia *m) { (void)m; }

/* The elements half, with no engine: `Media.Element` -- the only way a
 * wrapper could come to exist -- refuses, naming the package, and every verb
 * under it answers the same sentence (unreachably, but compiled, so the
 * tables above have their entries in both builds). */
static JSValue media_element(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

static JSValue elem_add(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

static JSValue elem_link(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

static JSValue elem_pad(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

static JSValue elem_set(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

static JSValue elem_get(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

static JSValue elem_eos(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

static JSValue elem_seek(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

static JSValue elem_on(JSContext *ctx, JSValueConst this_val, int argc,
                       JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

static JSValue elem_get_bus(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return media_refuse(ctx);
}

static JSValue elem_get_state(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return media_refuse(ctx);
}

static JSValue elem_get_duration(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return media_refuse(ctx);
}

static JSValue elem_get_position(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return media_refuse(ctx);
}

static JSValue elem_set_state(JSContext *ctx, JSValueConst this_val,
                              JSValueConst val)
{
    (void)this_val; (void)val;
    return media_refuse(ctx);
}

static JSValue pad_get_name(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return media_refuse(ctx);
}

static JSValue pad_get_caps(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return media_refuse(ctx);
}

static JSValue pad_link(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

static JSValue bus_on(JSContext *ctx, JSValueConst this_val, int argc,
                      JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

static JSValue media_devices(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

/* What a file is needs the engine that reads it: refused like the rest, so a
 * program that asks learns why rather than getting `null`, which would mean
 * "not a media file". */
static JSValue probe_media(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

static JSValue device_get_name(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return media_refuse(ctx);
}

static JSValue device_get_class(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return media_refuse(ctx);
}

static JSValue device_get_modes(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return media_refuse(ctx);
}

static JSValue device_get_properties(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return media_refuse(ctx);
}

static JSValue device_element(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return media_refuse(ctx);
}

#ifdef MEDIA_VIDEO
/* Letting go of nothing is answered; anything else could only have come from
 * `Media.Element`, which refuses first -- so this refusal is the same one. */
static JSValue video_attach(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv)
{
    if (!bta_this(ctx, this_val))
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Attach expects (sink), or null to let go");
    if (JS_IsNull(argv[0]) || JS_IsUndefined(argv[0]))
        return JS_UNDEFINED;
    return media_refuse(ctx);
}
#endif /* MEDIA_VIDEO */

static void elem_teardown(BtaElem *e) { elem_signals_destroy(e); }
static void pad_teardown(BtaPad *p)   { (void)p; }
static void bus_teardown(BtaBus *b)   { (void)b; }
static void media_calls_cleanup(void) { }

#endif
