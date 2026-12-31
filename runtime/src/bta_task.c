/*
 * Task -- a class that runs in a thread of its own.
 *
 *     class Sizer extends Task {
 *         Run(msg) { ...; return { size, files }; }
 *     }
 *     const t = new Sizer();
 *     t.Progress = (p) => count(p);
 *     t.Done     = (r) => show(r);
 *     t.Start({ root: dir });
 *
 * One shot: a Task runs once, answers exactly once (`Done` xor `Error`), and
 * is done.  Work that repeats is a new Task, the way a child that runs again
 * is a new `Exec`.  The surface is docs/reference/globals/Task.md and the
 * design record is docs/notes/task-threads.md; what is here is how.
 *
 * ## Why threads, and why shaped like this
 *
 * The language has no `Promise` and no `async`, deliberately, and `Exec.Wait`
 * freezes the window -- so a long computation had two shapes: chopped into
 * `Timer` slices in-process, or a child process through `Exec`.  A Task is the
 * third: real parallelism without serialising through a pipe, for the program
 * that totals a hundred thousand rows while the window stays alive.  Gambas
 * names it `Task` too, Qt watches a `QFuture`, .NET cancels cooperatively; this
 * one speaks Bintana -- a class extended, instantiated to start, callbacks by
 * property like `Timer.Tick`.
 *
 * ## A worker is this language, not a subset of it
 *
 * QuickJS runtimes are not thread-safe, so each task gets a runtime and a
 * context of its own.  What it does *not* get is a second implementation of
 * anything: `task_build_worker` below runs the same `init` functions
 * `install_globals` runs and evaluates the same `rad.js`, so the worker holds
 * the real `Decimal` out of bta_decimal.c, the real `Bytes`, the real
 * `Dictionary`, `Regex`, `Record` and `Table`.
 *
 * That is possible because a class id crosses runtimes, which a first attempt
 * at this file assumed it could not.  `JS_NewClassID` allocates out of
 * `rt->js_class_id_alloc` (per runtime), and `JS_NewClass1` accepts any id
 * under 65536 and grows `rt->class_array` to fit -- so an id the main runtime
 * assigned registers verbatim here.  The module-level `static JSClassID`
 * variables are process-global C storage, but `install_globals` finishes
 * before any thread exists, which makes every one of them written once at boot
 * and read-only forever after.
 *
 * ## What it does not get, and the rule that decides
 *
 * **Whether it would leave a callback hanging off an event loop.**  Not
 * whether it writes: `File.Save` is `g_file_set_contents` and is no less safe
 * from a thread than the `Exec` that already writes beside the window.  What
 * cannot cross is a `GFileMonitor` or a `GSource`, because it would fire on
 * the main thread holding this context -- and GTK, because GTK off the main
 * thread is a crash and not an error (`bta_ctor` refuses it where widgets are
 * built).  A worker computes and reports; what is drawn stays where the
 * answer arrives.
 *
 * Measured against the tree, every piece of mutable process-global state in
 * the modules a worker runs is five variables, all in bta_sys.c --
 * `watch_jobs`, `exec_jobs`, `timers`, `paste_jobs`, `dialog_jobs` -- and the
 * rule already takes all five.  That is not luck: what keeps a global list is
 * what has work in flight, and what has work in flight is what has callbacks.
 *
 * ## A worker writes, and what that costs is not what it looks like
 *
 * The eleven verbs that change the disk were refused here once, on the
 * grounds that two writers need a lock to order them.  That named a real gap
 * and pointed it at the wrong danger: `g_file_set_contents` writes a
 * temporary and renames over the target, so two threads saving one path
 * produce one of the two whole files and never a torn one, and `unlink` and
 * `rename` are a syscall each.
 *
 * The cost of concurrency here is the **lost update** -- read, change, write
 * from two threads, and the first thread's change never happened -- and no
 * automatic lock reaches it, because the gap is *between* two calls and only
 * the program knows which two.  `Lock.Hold(name, fn)` is the tool for that,
 * and it is something to reach for rather than a condition of writing at all,
 * which is why the verbs came back before it arrived.
 *
 * ## Stopping is asked, and only then forced
 *
 * `Stop()` raises a flag the worker can read as `this.Stopping`, and the
 * engine's interrupt handler deliberately ignores it: a `Run` that watches
 * gets to `Report` what it has and return, so the nine subtrees it already
 * measured arrive instead of being thrown away.  `KillAfter` milliseconds
 * later, a `Run` that was not watching is ended where it stands.  Two stages
 * and the same two names as `Exec`'s guard, because it is the same bargain --
 * ask, then insist.  Delphi spells the flag `Terminated`, BackgroundWorker
 * `CancellationPending`, Qt `isCanceled()`; every runtime with threads has
 * one, because a thread cannot be shot the way a child can.
 *
 * ## What crosses
 *
 * Nothing is shared: the argument, the progress reports and the answer cross
 * as **text**, serialised on one side and parsed on the other, so no JS value
 * is ever touched from two threads.  That is also what makes teardown
 * joinable rather than hopeful.
 *
 * A message is a tree of plain data -- objects, arrays, strings, numbers,
 * booleans, null -- plus the value types that have a spelling: `Decimal`
 * (`{$decimal: "19.90"}`), `Bytes` (`{$bytes: "<base64>"}`) and `Date`
 * (`{$date: <epoch ms>}`), each rebuilt through the same class on the far
 * side.  Both directions run the same two functions, because both sides have
 * the same classes.  Anything else (functions, class instances, cycles,
 * `undefined`, non-finite numbers, an invalid `Date`) is **refused out loud**,
 * because `JSON.stringify` would drop or null half of that list in silence,
 * and a silent subset is how a total goes wrong on exactly one machine.
 */
#include "bta.h"

#include <math.h>
#include <string.h>

/* The tag a decimal travels under, both ways.  An object with a string
 * `$decimal` *is* a decimal -- own it explicitly and nothing collides with it
 * by accident. */
#define TASK_DEC_TAG "$decimal"
#define TASK_BYTES_TAG "$bytes"
#define TASK_DATE_TAG "$date"

/* ------------------------------------------------------------------ mode */

/* Which runtimes are workers, and which jobs are live: process-global lists
 * under one mutex.  A flag on the context would not do -- the question is
 * asked about contexts (`bta_task_is_worker`) and the runtimes are what come
 * and go.  Entries are added before a worker evaluates anything and removed
 * before its runtime is freed; join orders all of it. */
static GMutex task_lock;
static GList *task_rts;
static GList *task_jobs;
/* The live-task ceiling, `Task.Limit`; 0 is no limit.  Main thread only. */
static gint task_limit;

/* Signalled by a worker on its way out, waited on by teardown.  `g_thread_join`
 * has no bounded form, and a join that cannot end is how a program stops
 * closing; see bta_task_cleanup. */
static GCond task_ended;
static GCond    task_room;        /* reports were taken off a full queue */

/* The thread bta_task_init ran on: every delivery below must run there.  The
 * worker registers its own class through task_install(), which is why the
 * thread is recorded in bta_task_init and not in the shared half -- a worker
 * calling it would overwrite the answer with its own thread. */
static GThread *task_main_thread;

static bool task_on_main(void)
{
    return g_thread_self() == task_main_thread;
}

bool bta_task_is_worker(JSContext *ctx)
{
    JSRuntime *rt = JS_GetRuntime(ctx);
    bool       found;

    g_mutex_lock(&task_lock);
    found = g_list_find(task_rts, rt) != NULL;
    g_mutex_unlock(&task_lock);
    return found;
}

/* ------------------------------------------------------------------ jobs */

typedef struct BtaTaskJob BtaTaskJob;

struct BtaTaskJob {
    /* The live reference plus one per queued idle source -- atomic, because the
     * worker thread takes one.  See task_job_ref. */
    gint       refs;
    JSContext *ctx;             /* main context, borrowed */
    JSValue    self;            /* the proxy, Dup'd: it outlives being dropped */
    /*
     * 0 run, 1 asked to stop, 2 timed out, 3 forced -- atomic.
     *
     * **Two stages, like Exec's.**  1 is cooperative: the interrupt handler
     * leaves it alone, so `Run` sees `this.Stopping` and can report what it
     * has and return.  3 is what happens `KillAfter` milliseconds later if it
     * did not, and 2 is the guard doing the same for a different reason --
     * which is why they are separate numbers: the ending has to say which.
     */
    volatile gint stop;
    bool       dead;            /* teardown owns it; deliver touches no JS */
    bool       ended;           /* the thread is on its way out, under task_lock */
    GThread   *thread;
    GCancellable *cancel;       /* the job's own: `Stop`, `Timeout` and `KillAfter` cancel it */
    GCancellable *hard;         /* *end now*: `Timeout`, `KillAfter`, teardown -- reaches
                                 * every blocking call, handed a token or not */
    gulong     cancel_link;     /* what wakes `stop` when `cancel` is raised */
    GCancellable *shared;       /* `Start`'s Cancellable argument, or NULL; only read */
    gulong     shared_link;     /* forwards `shared` into `cancel`, one way */
    guint      timeout_src;
    guint      force_src;       /* the second stage of a Stop */
    gint64     force_at;        /* when it is due, monotonic */
    long       timeout_ms;
    char      *class_name;
    char      *file_text;
    char      *file_path;
    char      *msg_json;
    char      *app_name;
    char      *app_version;
    char      *app_dir;
    char      *language;    /* the catalogue in use at Start, for this worker */
    GPtrArray *app_libs;    /* what `uses` resolved to, for the file's imports */
    GPtrArray *plugins;     /* bta_plugins_for_tasks at Start: records borrowed */
    char      *app_config;
    char      *app_data;
    char      *app_cache;
    char      *app_id;
    char      *app_exe;         /* "" where the platform will not say */
    char     **app_args;        /* NULL-terminated copy */
    GQueue    *reports;         /* char* JSON, FIFO, under task_lock */
    bool       drain_queued;    /* one idle source per batch, not per report */
    char      *result_json;     /* written before the final invoke */
    int        fail;            /* 0 ok, 1 error, 2 cancelled, 3 timeout */
    char      *fail_msg;
    char      *fail_stack;
};

/* How many workers the last bta_task_cleanup cast adrift: written once, at
 * teardown, by the thread that runs it, and read after it by the same thread
 * (bta_plugins_cleanup). */
static guint task_adrift_count;

guint bta_task_adrift(void)
{
    return task_adrift_count;
}

guint bta_task_pending(void)
{
    guint n;

    g_mutex_lock(&task_lock);
    n = g_list_length(task_jobs);
    g_mutex_unlock(&task_lock);
    return n;
}

/* The live job this proxy belongs to, or NULL.  Compared by object identity:
 * a wrapper is one object, and two proxies never share one.  The caller holds
 * task_lock. */
static BtaTaskJob *task_find_locked(JSValueConst self)
{
    if (!JS_IsObject(self))
        return NULL;
    for (GList *l = task_jobs; l; l = l->next) {
        BtaTaskJob *job = l->data;

        if (JS_VALUE_GET_PTR(job->self) == JS_VALUE_GET_PTR(self))
            return job;
    }
    return NULL;
}

/*
 * **Refcounted, because two of its four sources are queued from the worker
 * thread.**
 *
 * `task_deliver` and `task_progress_drain` are handed the job as their
 * `user_data` from inside `task_thread`, while the main loop may be dispatching
 * concurrently.  Keeping their source ids on the job -- the way `timeout_src`
 * and `force_src` are kept, which is the obvious symmetry to reach for -- does
 * not work here: the loop can dispatch the source and free the job before
 * `g_idle_add_full` has returned into the assignment, and the worker then
 * writes an id into freed memory.  Those two are safe only because they are
 * armed on *this* thread.
 *
 * A reference per queued source answers it without a lock and without an id:
 * `task_job_ref` is taken before the source is attached and `task_job_unref` is
 * its `GDestroyNotify`, so the job outlives any source that points at it
 * whether that source is dispatched or destroyed with the context.
 *
 * The **live** reference -- the one taken at creation -- belongs to whoever
 * takes the job off `task_jobs`, which is `task_deliver` for an ordinary ending
 * and `bta_task_cleanup` for teardown.  `job->dead` is set in exactly one place
 * and tells them apart.  A worker cast adrift keeps its live reference for
 * good, which is the same deliberate leak as before, said in the vocabulary of
 * the rest of the file: freeing memory a live thread still writes to is worse.
 */
static BtaTaskJob *task_job_ref(BtaTaskJob *job)
{
    g_atomic_int_inc(&job->refs);
    return job;
}

static void task_job_unref(gpointer data)
{
    BtaTaskJob *job = data;

    if (!g_atomic_int_dec_and_test(&job->refs))
        return;

    g_free(job->class_name);
    g_free(job->file_text);
    g_free(job->file_path);
    g_free(job->msg_json);
    if (job->shared_link)
        g_cancellable_disconnect(job->shared, job->shared_link);
    g_clear_object(&job->shared);
    if (job->cancel_link)
        g_cancellable_disconnect(job->cancel, job->cancel_link);
    g_clear_object(&job->cancel);
    g_clear_object(&job->hard);
    g_free(job->app_name);
    g_free(job->app_version);
    g_free(job->app_dir);
    g_free(job->language);
    if (job->app_libs)
        g_ptr_array_unref(job->app_libs);
    if (job->plugins)
        g_ptr_array_unref(job->plugins);
    g_free(job->app_config);
    g_free(job->app_data);
    g_free(job->app_cache);
    g_free(job->app_id);
    g_free(job->app_exe);
    g_strfreev(job->app_args);
    g_queue_free_full(job->reports, g_free);
    g_free(job->result_json);
    g_free(job->fail_msg);
    g_free(job->fail_stack);
    g_free(job);
}

/* ------------------------------------------------------------------ class */

/* One id for the process, registered into every runtime that needs it: see the
 * header note.  A worker's `class Sizer extends Task` resolves to this same
 * class, which is why the worker needs no wrapper of its own. */
static JSClassID task_class_id;

static JSClassDef task_class = {
    "Task",
    /* No finalizer: a proxy holds no native state of its own.  The job lives
     * in the live list and is freed at delivery or teardown. */
    .finalizer = NULL,
};

/* The per-worker environment, hung off the worker runtime as its opaque.
 * Nothing else in the runtime reads that slot -- the main thread writes its
 * BtaApp there and no module asks for it back -- so a worker is free to use
 * it, and `Report` finds its job without a lookup. */
typedef struct {
    BtaTaskJob *job;
} BtaTaskEnv;

static BtaTaskEnv *task_env(JSContext *ctx)
{
    if (!bta_task_is_worker(ctx))
        return NULL;
    return JS_GetRuntimeOpaque(JS_GetRuntime(ctx));
}

/*
 * The job's *end now* signal, for every blocking call a worker makes, or NULL
 * on the main thread.  Borrowed: the job owns it and outlives the call.
 *
 * Two signals, because a stop has two stages.  `this.Cancellable` is the
 * asking one -- `Stop()` raises it at once, and it reaches only the calls
 * `Run` handed it, so a `Run` winding down after `Stopping` can still read
 * and run things.  This one is the insisting one: `Timeout`, `KillAfter` and
 * teardown raise it, and `bta_cancel_scope` links it to every blocking call
 * whatever it was handed.  With only the first, a `Timeout` of 2 s on a `Run`
 * blocked in `sleep 8` -- handed nothing -- ended at 8 s, and on a command
 * that never ends, never: a deadline that did not end the task.
 */
GCancellable *bta_task_hard_cancellable(JSContext *ctx)
{
    BtaTaskEnv *env = task_env(ctx);

    return env && env->job ? env->job->hard : NULL;
}

/* Raise both of a job's signals: the stage that insists. */
static void task_end_now(BtaTaskJob *job)
{
    if (job->cancel)
        g_cancellable_cancel(job->cancel);
    if (job->hard)
        g_cancellable_cancel(job->hard);
}

/* The job's signal was raised -- forwarded from a shared `Cancellable`, or by
 * `Stop`/`Timeout`/`KillAfter`, which set `stop` first: the task is asked to
 * stop, exactly as `Stop()` asks it.  It does not force the run -- only `Stop` has a
 * `KillAfter` -- and it leaves a timeout or a forced stop as it found it. */
static void task_cancelled(GCancellable *cancel, gpointer data)
{
    BtaTaskJob *job = data;

    (void)cancel;
    if (g_atomic_int_get(&job->stop) == 0)
        g_atomic_int_set(&job->stop, 1);
}

static JSValue task_start(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv);
static JSValue task_stop(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv);
static JSValue task_report(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv);
static JSValue task_get_stopping(JSContext *ctx, JSValueConst this_val);
static gboolean task_deliver(gpointer data);

/* One table for every runtime: it is constant data, and what differs per
 * runtime is nothing at all.  It is also what tests/api.sh reads, so a member
 * here without a row in docs/llm/library.md fails the build. */
static const JSCFunctionListEntry task_props[] = {
    /* Start(data, [options], [cancellable])
     *   serialises the message, loads the class's file in a fresh runtime on
     *   a fresh thread, builds the class, and calls `Run(msg)`. **Once** — a
     *   second `Start` is refused; work that repeats is a new `Task`. A
     *   `Cancellable` last stops it when raised, and stops every task given
     *   the same one; raised already, `Run` is not called and the task ends
     *   `Cancelled`
     *   @options Timeout
     */
    JS_CFUNC_DEF("Start",  3, task_start),
    /* Stop([options])
     *   **asks** it to end, and enforces `KillAfter` ms later (5000 by
     *   default, 0 = at once). Two stages like `Exec`'s guard. Raises
     *   `this.Cancellable` at once, so a blocking call `Run` handed it
     *   returns; at `KillAfter` every blocking call ends, handed it or not,
     *   as at the `Timeout`. Said again, or after the `Cancellable`, it can
     *   bring the end closer and not put it off. Answers whether there was a
     *   live job to ask
     *   @options KillAfter
     */
    JS_CFUNC_DEF("Stop",   1, task_stop),
    /* Report(value)
     *   the worker's voice, called from `Run`; arrives as `Progress`.
     *   `this.Report` on a proxy is refused
     */
    JS_CFUNC_DEF("Report", 1, task_report),
    /* Stopping
     *   inside `Run`: `true` once `Stop()` has asked, so the job can `Report`
     *   what it has and return. Delphi's `Terminated`, BackgroundWorker's
     *   `CancellationPending`
     */
    JS_CGETSET_DEF("Stopping", task_get_stopping, NULL),
};

static JSValue task_get_limit(JSContext *ctx, JSValueConst this_val)
{
    (void)ctx; (void)this_val;
    return JS_NewInt32(ctx, task_limit);
}

static JSValue task_set_limit(JSContext *ctx, JSValueConst this_val,
                              JSValueConst val)
{
    double n;

    (void)this_val;
    /*
     * **Whole, finite and in range, or refused.**  `JS_ToInt32` made a number
     * of anything that was one: `NaN`, `Infinity` and `-0.5` became 0 -- which
     * here is *no limit* -- and `4294967297` wrapped to a limit of 1.  A
     * fraction is refused rather than truncated for the same reason: `0.5`
     * truncated is the ceiling taken away.
     */
    if (!JS_IsNumber(val))
        return JS_ThrowTypeError(ctx, "Task.Limit is a whole number of tasks, "
                                      "0 for no limit");
    if (!bta_to_number(ctx, val, "Task.Limit", &n))
        return JS_EXCEPTION;
    if (n < 0)
        return JS_ThrowRangeError(ctx, "Task.Limit cannot be negative; 0 "
                                       "means no limit");
    if (n != floor(n) || n > (double)INT32_MAX) {
        /* Said the way the program wrote it: `Infinity`, `10000000000`. */
        const char *had = JS_ToCString(ctx, val);
        JSValue     e   = n != floor(n)
            ? JS_ThrowRangeError(ctx, "Task.Limit: %s is not a whole number "
                                      "of tasks; 0 means no limit",
                                 had ? had : "?")
            : JS_ThrowRangeError(ctx, "Task.Limit: %s is more tasks than a "
                                      "limit holds; 0 means no limit",
                                 had ? had : "?");

        JS_FreeCString(ctx, had);
        return e;
    }
    task_limit = (int)n;
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry task_statics[] = {
    /* Limit
     *   the most tasks alive at once, `0` (the default) for no limit. A `Start`
     *   over it is refused rather than queued; the program waits for an answer
     *   or raises it. **A whole number**: a fraction, `NaN`, `Infinity` or a
     *   count past 2³¹ is refused and the ceiling stays. One thread and one
     *   runtime per task is what makes a ceiling worth having. Was
     *   `Task.Max([limit])`, a method that read with no argument and wrote
     *   with one
     */
    JS_CGETSET_DEF("Limit", task_get_limit, task_set_limit),
};

static JSValue task_construct(JSContext *ctx, JSValueConst new_target,
                              int argc, JSValueConst *argv)
{
    JSValue     name;
    const char *s;
    bool        direct;
    JSValue     proto, obj;

    /* Abstract, the way Widget's own abstract classes are: `new Task()` is a
     * base with no work in it, and the name on new_target is what tells it
     * apart from `new Sizer()` without keeping the constructor around. */
    name = JS_GetPropertyStr(ctx, new_target, "name");
    s = JS_ToCString(ctx, name);
    direct = s && g_str_equal(s, "Task");
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, name);
    if (direct)
        return JS_ThrowTypeError(ctx, "Task is abstract: extend it with a class "
                                      "of your own");

    proto = JS_GetPropertyStr(ctx, new_target, "prototype");
    if (JS_IsException(proto))
        return proto;
    obj = JS_NewObjectProtoClass(ctx, proto, task_class_id);
    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj))
        return obj;

    /* Inside a worker this is the real thing, built by the thread below to run
     * `Run` on: no handlers, no state, and `Start` refuses there.
     * `this.Cancellable` is the job's own signal -- what `Stop`, `Timeout`
     * and `KillAfter` raise, and what a shared token forwards into -- so
     * handing it to a blocking call is how that call hears all of them.  Not
     * the shared token itself: raising that is the main thread's to do, and a
     * call given it would not hear this task's own `Stop`. */
    if (bta_task_is_worker(ctx)) {
        BtaTaskEnv *env = task_env(ctx);

        if (env && env->job) {
            JSValue signal = bta_cancellable_new(ctx, env->job->cancel);

            if (JS_IsException(signal) ||
                JS_DefinePropertyValueStr(ctx, obj, "Cancellable", signal,
                                          JS_PROP_CONFIGURABLE |
                                          JS_PROP_ENUMERABLE) < 0) {
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
        }
        return obj;
    }

    /* Plain values, the way an Exec handle carries its state: what the proxy
     * is doing is read off it, and `__started` is what keeps a Task to one
     * run -- the `__` spelling widget wrappers already use for what is ours
     * and not the program's. */
    JS_SetPropertyStr(ctx, obj, "Running", JS_FALSE);
    /*
     * Two flags and not one, because `Error` carries three endings and a
     * program that had to tell them apart could only match on the message --
     * which is what the suite was doing, and a test reaching into a sentence
     * is the API saying it has no answer.  `e.Cancelled` and `e.Error` are
     * separate in BackgroundWorker for exactly this reason.
     */
    JS_SetPropertyStr(ctx, obj, "TimedOut", JS_FALSE);
    JS_SetPropertyStr(ctx, obj, "Cancelled", JS_FALSE);
    JS_SetPropertyStr(ctx, obj, "Done", JS_NULL);
    JS_SetPropertyStr(ctx, obj, "Error", JS_NULL);
    JS_SetPropertyStr(ctx, obj, "Progress", JS_NULL);
    JS_SetPropertyStr(ctx, obj, "__started", JS_FALSE);
    return obj;
}

/* The half both sides run.  Registering the same id into a second runtime is
 * the whole trick this file turns on; see the header. */
static void task_install(JSContext *ctx, JSValue global)
{
    JSRuntime *rt = JS_GetRuntime(ctx);
    JSValue    proto, ctor;

    JS_NewClassID(rt, &task_class_id);
    JS_NewClass(rt, task_class_id, &task_class);

    proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, proto, task_props, G_N_ELEMENTS(task_props));
    JS_SetClassProto(ctx, task_class_id, proto);

    ctor = JS_NewCFunction2(ctx, task_construct, "Task", 0,
                            JS_CFUNC_constructor, 0);
    JS_SetConstructor(ctx, ctor, proto);
    if (!bta_task_is_worker(ctx))
        JS_SetPropertyFunctionList(ctx, ctor, task_statics,
                                   G_N_ELEMENTS(task_statics));
    JS_SetPropertyStr(ctx, global, "Task", ctor);
}

void bta_task_init(JSContext *ctx, JSValue global)
{
    /* The main thread records itself; a worker must not overwrite it, and
     * `task_install` already leaves the statics to the main thread alone. */
    if (!bta_task_is_worker(ctx))
        task_main_thread = g_thread_self();
    task_install(ctx, global);
}

/* ----------------------------------------------- the .js index (workers) */

/* Which file declares a task class: `<name>.js` anywhere in the project or
 * its libraries, the project shadowing a library, the nearer file winning and
 * two at one depth meaning neither.  The same bargain index_forms makes for
 * `.form` files, over `.js` instead -- reading the other index would have
 * meant reaching through statics that are only true about forms. */
typedef struct {
    char *path;                 /* NULL = two files claimed this name */
    int   depth;
} JsEntry;

static GHashTable *js_index;
static char       *js_index_dir;

static void js_entry_free(gpointer p)
{
    JsEntry *e = p;

    g_free(e->path);
    g_free(e);
}

static void js_add(GHashTable *out, const char *key, const char *path, int depth)
{
    JsEntry *had = g_hash_table_lookup(out, key);

    if (!had) {
        JsEntry *e = g_new0(JsEntry, 1);

        e->path  = g_strdup(path);
        e->depth = depth;
        g_hash_table_insert(out, g_strdup(key), e);
        return;
    }
    if (had->path && depth < had->depth) {
        g_free(had->path);
        had->path  = g_strdup(path);
        had->depth = depth;
    } else if (depth == had->depth) {
        g_free(had->path);
        had->path = NULL;
    }
}

static bool js_is_ident(const char *name)
{
    if (!name || (!g_ascii_isalpha(name[0]) && name[0] != '_' && name[0] != '$'))
        return false;
    for (const char *p = name + 1; *p; p++)
        if (!g_ascii_isalnum(*p) && *p != '_' && *p != '$')
            return false;
    return true;
}

static void js_walk(GHashTable *out, const char *dir, const char *prefix,
                    int depth)
{
    GDir       *d = g_dir_open(dir, 0, NULL);
    const char *name;

    if (!d)
        return;
    while ((name = g_dir_read_name(d))) {
        char *path;

        if (name[0] == '.')
            continue;
        path = g_build_filename(dir, name, NULL);
        if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
            /* A folder the code cannot name is not a namespace either: what is
             * underneath stays findable by its bare name, like index_forms. */
            if (js_is_ident(name)) {
                char *sub = prefix ? g_strjoin(".", prefix, name, NULL)
                                   : g_strdup(name);

                js_walk(out, path, sub, depth + 1);
                g_free(sub);
            } else {
                js_walk(out, path, prefix, depth + 1);
            }
        } else if (g_str_has_suffix(name, ".js")) {
            char *base = g_strndup(name, strlen(name) - 3);

            js_add(out, base, path, depth);
            if (prefix) {
                char *qual = g_strjoin(".", prefix, base, NULL);

                js_add(out, qual, path, depth);
                g_free(qual);
            }
            g_free(base);
        }
        g_free(path);
    }
    g_dir_close(d);
}

/* The project and its libraries, walked into the cache from scratch. */
static void js_index_build(BtaApp *app)
{
    g_clear_pointer(&js_index, g_hash_table_unref);
    g_free(js_index_dir);
    js_index_dir = g_strdup(app->dir);
    js_index     = g_hash_table_new_full(g_str_hash, g_str_equal,
                                         g_free, js_entry_free);
    js_walk(js_index, app->dir, NULL, 0);
    if (app->libs)
        for (guint i = 0; i < app->libs->len; i++)
            js_walk(js_index, app->libs->pdata[i], NULL, 0);
}

/* Qualified first, then the bare name: a `Jobs.Sizer` may be declared in a file
 * that only says `Sizer`. */
static JsEntry *js_index_find(const char *class_name)
{
    JsEntry    *e = g_hash_table_lookup(js_index, class_name);
    const char *dot;

    if (!e && (dot = strrchr(class_name, '.'))) {
        char *bare = g_strdup(dot + 1);

        e = g_hash_table_lookup(js_index, bare);
        g_free(bare);
    }
    return e;
}

/*
 * The path of the file declaring this class: a path, "" when two files claim
 * the name, NULL when none does.  Borrowed -- the table owns it.  One project
 * per process, so one cache keyed by its directory.  Main thread only: Start is
 * where it is read.
 *
 * **A miss is not believed until the index has been rebuilt**, which is the
 * same rule `form_path` runs on and for the same reason: the other answer is a
 * `<Name>.js` that appeared since, which is the normal state of affairs while
 * an IDE writes files in the directory it is running from.  The comment here
 * claimed that rebuild for a long time while the code only rebuilt when the
 * cache was absent or the project directory had changed, so a task class
 * created after the first `Start` stayed invisible for the life of the process.
 *
 * It costs less here than it does in `form_path`, which is what settles it: a
 * miss means `Task.Start` is about to throw *cannot find task class*, so the
 * walk is on the path that was going to fail anyway, and never on the one that
 * succeeds.
 */
static const char *task_class_file(BtaApp *app, const char *class_name)
{
    bool     fresh = false;
    JsEntry *e;

    if (!js_index || !js_index_dir || !g_str_equal(js_index_dir, app->dir)) {
        js_index_build(app);
        fresh = true;
    }

    e = js_index_find(class_name);
    if (!e && !fresh) {
        js_index_build(app);
        e = js_index_find(class_name);
    }
    if (!e)
        return NULL;
    return e->path ? e->path : "";
}

/*
 * The file to load for this class: the one it is written in, when that file is
 * named after it (`Job.js`, or this platform's `Job.linux.js`).  Two modules
 * may each export a `Job`, and `import` is how the program said which; the name
 * alone could only refuse both.  A class declared in a file named after
 * something else goes by the index, which asks for a file of its own.
 */
static char *task_file(JSContext *ctx, BtaApp *app, JSValueConst ctor,
                       const char *class_name)
{
    char *source = bta_class_source(ctx, ctor);

    if (source) {
        char  *base = g_path_get_basename(source);
        size_t n    = strlen(class_name);
        bool   own  = n && !strncmp(base, class_name, n) && base[n] == '.' &&
                      g_file_test(source, G_FILE_TEST_IS_REGULAR);

        g_free(base);
        if (own)
            return source;
        g_free(source);
    }

    const char *found = app ? task_class_file(app, class_name) : NULL;
    return g_strdup(found);
}

/* -------------------------------------------------------- crossing values */

/* `Decimal.prototype` in this context, or JS_UNDEFINED.  Both sides have the
 * class, so both sides ask the same question of their own global -- which is
 * what makes pack and unpack symmetric and this file short. */
static JSValue task_dec_proto(JSContext *ctx)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue dec    = JS_GetPropertyStr(ctx, global, "Decimal");
    JSValue proto;

    JS_FreeValue(ctx, global);
    if (!JS_IsObject(dec)) {
        JS_FreeValue(ctx, dec);
        return JS_UNDEFINED;
    }
    proto = JS_GetPropertyStr(ctx, dec, "prototype");
    JS_FreeValue(ctx, dec);
    if (JS_IsException(proto)) {
        JS_FreeValue(ctx, proto);
        return JS_UNDEFINED;
    }
    return proto;
}

static bool task_is_dec(JSContext *ctx, JSValueConst dec_proto, JSValueConst v)
{
    JSValue proto;
    bool    is;

    if (!JS_IsObject(v) || !JS_IsObject(dec_proto))
        return false;
    proto = JS_GetPrototype(ctx, v);
    is = !JS_IsException(proto) &&
         JS_VALUE_GET_PTR(proto) == JS_VALUE_GET_PTR(dec_proto);
    JS_FreeValue(ctx, proto);
    return is;
}

typedef struct {
    void  **seen;               /* the path from the root, for cycles */
    size_t  nseen;
    size_t  cap;
    int     depth;
    JSValue dec_proto;          /* borrowed */
} TaskWalk;

/* Plain data, or false.  What JSON would silently drop, null or mangle --
 * functions, class instances, cycles, `undefined`, non-finite numbers -- is
 * refused here instead, because a total computed from a quietly subsetted
 * message is wrong on exactly one machine.  The caller throws the one
 * sentence; this only answers. */
static bool task_check(JSContext *ctx, TaskWalk *w, JSValueConst v)
{
    bool   ok = true;
    void  *ptr;
    size_t blen = 0;

    if (w->depth > 200)
        return false;

    if (JS_IsString(v) || JS_IsBool(v) || JS_IsNull(v))
        return true;
    if (JS_IsNumber(v)) {
        double d = 0;

        JS_ToFloat64(ctx, &d, v);
        return isfinite(d);
    }
    if (!JS_IsObject(v))
        return false;

    /* A Date is terminal, and an invalid one has nothing to carry: its
     * `getTime` is NaN, which JSON would write as null in silence. */
    if (JS_IsDate(v)) {
        double d = 0;

        if (JS_ToFloat64(ctx, &d, v) < 0) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return false;
        }
        return isfinite(d);
    }

    /* A decimal is terminal: it crosses as its own digits. */
    if (task_is_dec(ctx, w->dec_proto, v))
        return true;

    /* Bytes travel as base64 under the tag below; the pointer is only the
     * yes/no here, and the shadow walk reads them for real. */
    if (bta_bytes_get(v, &blen))
        return true;

    ptr = JS_VALUE_GET_PTR(v);
    for (size_t i = 0; i < w->nseen; i++)
        if (w->seen[i] == ptr)
            return false;
    if (w->nseen == w->cap) {
        w->cap  = w->cap ? w->cap * 2 : 16;
        w->seen = g_realloc(w->seen, w->cap * sizeof(void *));
    }
    w->seen[w->nseen++] = ptr;

    if (JS_IsArray(v)) {
        int64_t len = 0;

        if (JS_GetLength(ctx, v, &len) < 0)
            ok = false;
        w->depth++;
        for (int64_t i = 0; i < len && ok; i++) {
            JSValue item = JS_GetPropertyUint32(ctx, v, (uint32_t)i);

            ok = !JS_IsException(item) && task_check(ctx, w, item);
            JS_FreeValue(ctx, item);
        }
        w->depth--;
    } else {
        JSValue proto = JS_GetPrototype(ctx, v);
        JSValue object_proto;
        bool    plain = false;

        {
            JSValue global = JS_GetGlobalObject(ctx);
            JSValue object = JS_GetPropertyStr(ctx, global, "Object");

            object_proto = JS_GetPropertyStr(ctx, object, "prototype");
            JS_FreeValue(ctx, object);
            JS_FreeValue(ctx, global);
        }
        if (!JS_IsException(proto) && !JS_IsException(object_proto) &&
            (JS_IsNull(proto) ||
             JS_VALUE_GET_PTR(proto) == JS_VALUE_GET_PTR(object_proto)))
            plain = true;
        JS_FreeValue(ctx, proto);
        JS_FreeValue(ctx, object_proto);

        if (!plain) {
            /* Anything with a class of its own -- a Record, a Day, a widget --
             * does not cross.  A record crosses as what Serialize writes. */
            ok = false;
        } else {
            JSPropertyEnum *tab = NULL;
            uint32_t        len = 0;

            w->depth++;
            if (JS_GetOwnPropertyNames(ctx, &tab, &len, v,
                                       JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
                ok = false;
            } else {
                for (uint32_t i = 0; i < len && ok; i++) {
                    JSValue item = JS_GetProperty(ctx, v, tab[i].atom);

                    ok = !JS_IsException(item) && task_check(ctx, w, item);
                    JS_FreeValue(ctx, item);
                }
                JS_FreePropertyEnum(ctx, tab, len);
            }
            w->depth--;
        }
    }

    w->nseen--;
    return ok;
}

/* Rewrite decimals as tagged text in a shadow tree, so the stringify
 * afterwards sees only plain data.  Mirrors the check above, and anything it
 * does not recognise is a bug in the check -- both walk the same values, so
 * the shadow never throws where the check passed.
 *
 * Properties are copied by **atom** and never through `JS_ToCString`: the
 * first version of this file leaked one C string per property of every message
 * it sent, because `JS_SetPropertyStr` does not take ownership of its name. */
static JSValue task_shadow(JSContext *ctx, JSValueConst dec_proto,
                           JSValueConst v)
{
    JSPropertyEnum *tab = NULL;
    uint32_t        len = 0;
    size_t          blen = 0;
    JSValue         out;

    if (JS_IsArray(v)) {
        int64_t n = 0;

        JS_GetLength(ctx, v, &n);
        out = JS_NewArray(ctx);
        if (JS_IsException(out))
            return out;
        for (int64_t i = 0; i < n; i++) {
            JSValue item = JS_GetPropertyUint32(ctx, v, (uint32_t)i);
            JSValue copy = JS_IsException(item)
                         ? JS_EXCEPTION : task_shadow(ctx, dec_proto, item);

            JS_FreeValue(ctx, item);
            if (JS_IsException(copy)) {
                JS_FreeValue(ctx, out);
                return JS_EXCEPTION;
            }
            JS_SetPropertyUint32(ctx, out, (uint32_t)i, copy);
        }
        return out;
    }

    const uint8_t *data = bta_bytes_get(v, &blen);

    if (data) {
        char   *b64 = g_base64_encode(data, blen);
        JSValue tag = JS_NewObject(ctx);

        if (JS_IsException(tag)) {
            g_free(b64);
            return tag;
        }
        JS_SetPropertyStr(ctx, tag, TASK_BYTES_TAG, JS_NewString(ctx, b64));
        g_free(b64);
        return tag;
    }

    if (!JS_IsObject(v))
        return JS_DupValue(ctx, v);

    if (JS_IsDate(v)) {
        double  ms = 0;
        JSValue tag;

        if (JS_ToFloat64(ctx, &ms, v) < 0)
            return JS_EXCEPTION;
        tag = JS_NewObject(ctx);
        if (JS_IsException(tag))
            return tag;
        JS_SetPropertyStr(ctx, tag, TASK_DATE_TAG, JS_NewFloat64(ctx, ms));
        return tag;
    }

    if (task_is_dec(ctx, dec_proto, v)) {
        /* Written down the way a file writes one: its own digits, exactly. */
        JSValue str = JS_ToString(ctx, v);
        JSValue tag;

        if (JS_IsException(str))
            return str;
        tag = JS_NewObject(ctx);
        if (JS_IsException(tag)) {
            JS_FreeValue(ctx, str);
            return tag;
        }
        JS_SetPropertyStr(ctx, tag, TASK_DEC_TAG, str);
        return tag;
    }

    out = JS_NewObject(ctx);
    if (JS_IsException(out))
        return out;
    if (JS_GetOwnPropertyNames(ctx, &tab, &len, v,
                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
        JS_FreeValue(ctx, out);
        return JS_EXCEPTION;
    }
    for (uint32_t i = 0; i < len; i++) {
        JSValue item = JS_GetProperty(ctx, v, tab[i].atom);
        JSValue copy = JS_IsException(item)
                     ? JS_EXCEPTION : task_shadow(ctx, dec_proto, item);

        JS_FreeValue(ctx, item);
        if (JS_IsException(copy)) {
            JS_FreePropertyEnum(ctx, tab, len);
            JS_FreeValue(ctx, out);
            return JS_EXCEPTION;
        }
        JS_SetProperty(ctx, out, tab[i].atom, copy);
    }
    JS_FreePropertyEnum(ctx, tab, len);
    return out;
}

/* Pack across: validate, turn decimals into tagged text, answer JSON.  The
 * stringify cannot surprise us afterwards -- whatever it drops was refused
 * above.  NULL with an exception pending.  The same function on both sides,
 * because both sides have the same `Decimal`. */
static char *task_pack(JSContext *ctx, JSValueConst v)
{
    TaskWalk w = { 0 };
    JSValue  dec_proto = task_dec_proto(ctx);
    JSValue  shadow = JS_UNDEFINED;
    char    *out = NULL;

    w.dec_proto = dec_proto;
    if (!task_check(ctx, &w, v)) {
        JS_ThrowTypeError(ctx, "Task: messages carry plain data -- objects, "
                               "arrays, strings, numbers, booleans, null, "
                               "dates, decimals and Bytes.  Functions, class "
                               "instances, cycles and `undefined` do not "
                               "cross; a Record crosses as what Serialize "
                               "writes");
        goto done;
    }

    shadow = task_shadow(ctx, dec_proto, v);
    if (JS_IsException(shadow))
        goto done;
    {
        JSValue global = JS_GetGlobalObject(ctx);
        JSValue json   = JS_GetPropertyStr(ctx, global, "JSON");
        JSValue str    = JS_GetPropertyStr(ctx, json, "stringify");
        JSValue r      = JS_Call(ctx, str, json, 1, (JSValueConst *)&shadow);

        if (!JS_IsException(r)) {
            const char *s = JS_ToCString(ctx, r);

            if (s)
                out = g_strdup(s);
            JS_FreeCString(ctx, s);
        }
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, str);
        JS_FreeValue(ctx, json);
        JS_FreeValue(ctx, global);
    }

done:
    JS_FreeValue(ctx, shadow);
    JS_FreeValue(ctx, dec_proto);
    g_free(w.seen);
    return out;
}

/* Tagged text back into decimals, in place.  What arrives was validated before
 * it was stringified, so anything unshaped here is an internal error and not a
 * refusal.  Takes ownership of `v`. */
static JSValue task_revive(JSContext *ctx, JSValueConst dec_ctor, JSValue v)
{
    JSPropertyEnum *tab = NULL;
    uint32_t        len = 0;

    if (!JS_IsObject(v))
        return v;

    if (!JS_IsArray(v)) {
        JSValue tagged = JS_GetPropertyStr(ctx, v, TASK_BYTES_TAG);

        if (JS_IsString(tagged)) {
            const char *b64 = JS_ToCString(ctx, tagged);
            gsize       n   = 0;
            guchar     *data;
            JSValue     bytes;

            if (!b64) {
                JS_FreeValue(ctx, tagged);
                JS_FreeValue(ctx, v);
                return JS_EXCEPTION;
            }
            data = g_base64_decode(b64, &n);
            bytes = bta_bytes_new(ctx, data, n);
            g_free(data);
            JS_FreeCString(ctx, b64);
            JS_FreeValue(ctx, tagged);
            JS_FreeValue(ctx, v);
            return bytes;
        }
        JS_FreeValue(ctx, tagged);

        tagged = JS_GetPropertyStr(ctx, v, TASK_DEC_TAG);
        if (JS_IsString(tagged)) {
            JSValue dec = JS_CallConstructor(ctx, dec_ctor, 1,
                                             (JSValueConst *)&tagged);

            JS_FreeValue(ctx, tagged);
            JS_FreeValue(ctx, v);
            return dec;
        }
        JS_FreeValue(ctx, tagged);

        tagged = JS_GetPropertyStr(ctx, v, TASK_DATE_TAG);
        if (JS_IsNumber(tagged)) {
            double  ms = 0;
            JSValue date;

            if (JS_ToFloat64(ctx, &ms, tagged) < 0) {
                JS_FreeValue(ctx, tagged);
                JS_FreeValue(ctx, v);
                return JS_EXCEPTION;
            }
            JS_FreeValue(ctx, tagged);
            JS_FreeValue(ctx, v);
            date = JS_NewDate(ctx, ms);
            return date;
        }
        JS_FreeValue(ctx, tagged);

        if (JS_GetOwnPropertyNames(ctx, &tab, &len, v,
                                   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
            JS_FreeValue(ctx, v);
            return JS_EXCEPTION;
        }
        for (uint32_t i = 0; i < len; i++) {
            JSValue item = JS_GetProperty(ctx, v, tab[i].atom);
            JSValue copy;

            if (JS_IsException(item)) {
                JS_FreePropertyEnum(ctx, tab, len);
                JS_FreeValue(ctx, v);
                return JS_EXCEPTION;
            }
            copy = task_revive(ctx, dec_ctor, item);
            if (JS_IsException(copy)) {
                JS_FreePropertyEnum(ctx, tab, len);
                JS_FreeValue(ctx, v);
                return JS_EXCEPTION;
            }
            JS_SetProperty(ctx, v, tab[i].atom, copy);
        }
        JS_FreePropertyEnum(ctx, tab, len);
        return v;
    }

    {
        int64_t n = 0;

        if (JS_GetLength(ctx, v, &n) < 0) {
            JS_FreeValue(ctx, v);
            return JS_EXCEPTION;
        }
        for (int64_t i = 0; i < n; i++) {
            JSValue item = JS_GetPropertyUint32(ctx, v, (uint32_t)i);
            JSValue copy;

            if (JS_IsException(item)) {
                JS_FreeValue(ctx, v);
                return JS_EXCEPTION;
            }
            copy = task_revive(ctx, dec_ctor, item);
            if (JS_IsException(copy)) {
                JS_FreeValue(ctx, v);
                return JS_EXCEPTION;
            }
            JS_SetPropertyUint32(ctx, v, (uint32_t)i, copy);
        }
        return v;
    }
}

static JSValue task_unpack(JSContext *ctx, const char *json)
{
    JSValue v = JS_ParseJSON(ctx, json, strlen(json), "<task>");
    JSValue global, dec, out;

    if (JS_IsException(v))
        return v;
    global = JS_GetGlobalObject(ctx);
    dec    = JS_GetPropertyStr(ctx, global, "Decimal");
    JS_FreeValue(ctx, global);
    if (!JS_IsObject(dec)) {
        JS_FreeValue(ctx, dec);
        JS_FreeValue(ctx, v);
        return JS_ThrowPlainError(ctx, "Task: no Decimal to unpack with");
    }
    out = task_revive(ctx, dec, v);
    JS_FreeValue(ctx, dec);
    return out;
}

/* ---------------------------------------------------------- worker setup */

static JSValue task_log(JSContext *ctx, JSValueConst this_val,
                        int argc, JSValueConst *argv, int magic)
{
    static const char *const levels[] = { "Debug", "Info", "Warning", "Error" };
    GString *line = g_string_new(NULL);

    g_string_append_printf(line, "Task %s:", levels[magic]);
    for (int i = 0; i < argc; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);

        g_string_append_printf(line, " %s", s ? s : "?");
        JS_FreeCString(ctx, s);
    }
    fprintf(stderr, "%s\n", line->str);
    g_string_free(line, TRUE);
    return JS_UNDEFINED;
}

/*
 * **A worker writes, and the eleven verbs that used to be refused are not.**
 *
 * They were refused with "two writers need a lock to order them", which named
 * a real gap and then pointed it at the wrong danger.  `File.Save` is
 * `g_file_set_contents`, which writes a temporary and renames over the target:
 * two threads saving one path cannot produce a torn file, only one of the two
 * whole ones.  `File.Delete` and `File.Rename` are `unlink` and `rename`, a
 * syscall each.  What is left -- `File.Copy`, `Directory.Copy`, `DeleteTree` --
 * leaves an intermediate state a reader can see, and so does the
 * `Exec.Run(["cp", ...])` nobody ever proposed to refuse.
 *
 * What concurrency actually costs here is the **lost update**: read, change,
 * write from two threads and the second one wins, so the first one's change
 * never happened.  No automatic lock fixes that, because the gap is *between*
 * two calls and only the program knows which two.  That is what `Lock.Hold`
 * is for, and it is a tool to reach for rather than a condition of writing at
 * all -- which is why these came back before it arrived.
 */

/* A verb that would hang a callback off the main loop, which is the one thing
 * a worker can never do: the source fires on the main thread holding this
 * context, and two threads in one runtime is not an error, it is corruption. */
static const char *const task_loopers[] = { "File.Watch" };

static JSValue task_no_loop(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv, int magic)
{
    return JS_ThrowTypeError(ctx, "%s: a task cannot hand work back to the "
                                  "main loop -- report it, and let the answer "
                                  "do it", task_loopers[magic]);
}

/* The worker's half of bta_close_hatches, and loud about a refusal for the same
 * reason -- see the note on delete_named in bta_runtime.c. */
static void task_delete(JSContext *ctx, JSValue global, const char *name)
{
    JSAtom atom = JS_NewAtom(ctx, name);
    int    gone = JS_DeleteProperty(ctx, global, atom, 0);

    JS_FreeAtom(ctx, atom);
    if (gone <= 0) {
        fprintf(stderr, "bintana: '%s' would not be deleted in a worker -- the "
                        "hatch is still open\n", name);
        if (gone < 0)
            JS_FreeValue(ctx, JS_GetException(ctx));
    }
}

/*
 * `Settings` is rad.js's, built on `File` and `Application.ConfigDirectory`.
 * A worker may read it -- `Get`, `Has`, `Keys` -- but `Set` would rewrite the
 * whole file from this runtime's own cache, and the main thread's changes
 * between the two reads would be lost.  The value goes back in `Report`/
 * `Done`, and the main thread saves it.
 */
static JSValue task_settings_write(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    return JS_ThrowTypeError(ctx, "Settings: a task cannot write settings -- "
                                  "report the value and let the main thread "
                                  "save it");
}

static void task_settings_readonly(JSContext *ctx, JSValue global)
{
    static const char *const writers[] = { "Set", "Delete", "Clear" };
    JSValue settings = JS_GetPropertyStr(ctx, global, "Settings");

    if (JS_IsObject(settings)) {
        for (size_t i = 0; i < G_N_ELEMENTS(writers); i++) {
            JSAtom atom = JS_NewAtom(ctx, writers[i]);

            JS_SetProperty(ctx, settings, atom,
                           JS_NewCFunction(ctx, task_settings_write,
                                           writers[i], 2));
            JS_FreeAtom(ctx, atom);
        }
    }
    JS_FreeValue(ctx, settings);
}

/* `Exec` in a worker is `Exec.Wait` and `Exec.Open` and nothing else: the
 * callback spelling attaches its sources to the main loop, which is the one
 * thing a worker keeps its hands off, and those two iterate a context of their
 * own.  The call itself says so rather than being undefined. */
static JSValue task_exec_async(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    return JS_ThrowTypeError(ctx, "Exec.Run: a task takes no callbacks -- use "
                                  "Exec.Wait, which runs and answers, or Exec.Open, "
                                  "which keeps the program to ask");
}

static void task_exec_wait_only(JSContext *ctx, JSValue global)
{
    JSValue exec = JS_GetPropertyStr(ctx, global, "Exec");
    JSValue wait = JS_IsObject(exec) ? JS_GetPropertyStr(ctx, exec, "Wait")
                                     : JS_UNDEFINED;
    JSValue open = JS_IsObject(exec) ? JS_GetPropertyStr(ctx, exec, "Open")
                                     : JS_UNDEFINED;
    JSValue only = JS_NewObject(ctx);

    JS_SetPropertyStr(ctx, only, "Run",
                      JS_NewCFunction(ctx, task_exec_async, "Run", 0));
    if (!JS_IsUndefined(wait))
        JS_SetPropertyStr(ctx, only, "Wait", wait);
    else
        JS_FreeValue(ctx, wait);
    if (!JS_IsUndefined(open))
        JS_SetPropertyStr(ctx, only, "Open", open);
    else
        JS_FreeValue(ctx, open);
    JS_SetPropertyStr(ctx, global, "Exec", only);
    JS_FreeValue(ctx, exec);
}

/* Replace `<object>.<verb>` with a refusal, keeping the verb's name so the
 * error says what was called rather than what replaced it. */
static void task_refuse(JSContext *ctx, JSValue global, const char *dotted,
                        JSCFunctionMagic *fn, int magic)
{
    const char *dot    = strchr(dotted, '.');
    char       *object = g_strndup(dotted, dot - dotted);
    JSValue     holder = JS_GetPropertyStr(ctx, global, object);

    if (JS_IsObject(holder))
        JS_SetPropertyStr(ctx, holder, dot + 1,
                          JS_NewCFunctionMagic(ctx, fn, dot + 1, 0,
                                               JS_CFUNC_generic_magic, magic));
    JS_FreeValue(ctx, holder);
    g_free(object);
}

/*
 * The worker's globals: this language, built the way install_globals builds
 * it, minus what the rule takes.
 *
 * The order matters and mirrors the main thread's: the classes first, then
 * rad.js (which captures what it needs), then the deletions, then the
 * hatches.  `Timer` and `Settings` are deleted *after* rad.js rather than
 * before, because rad.js is what creates them -- Timer out of the captured
 * `setTimeout`, which would fire on the main loop, and Settings out of a file
 * the main thread owns.
 */
static bool task_build_worker(JSContext *ctx, BtaTaskJob *job)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue r;

    JSValue logger = JS_NewObject(ctx);
    static const char *const levels[] = { "Debug", "Info", "Warning", "Error" };
    for (int i = 0; i < 4; i++)
        JS_SetPropertyStr(ctx, logger, levels[i],
                          JS_NewCFunctionMagic(ctx, task_log, levels[i], 1,
                                               JS_CFUNC_generic_magic, i));
    JS_SetPropertyStr(ctx, global, "Logger", logger);

    /* Application answers facts.  The verbs (Quit, OnError) and the questions
     * that render (the icon ones, DecorationLayout) do not cross threads, and
     * the lookups that walk the library path are the main thread's to answer. */
    JSValue application = JS_NewObject(ctx);
    /* Name
     *   from `project.btp`
     */
    JS_SetPropertyStr(ctx, application, "Name", JS_NewString(ctx, job->app_name));
    /* Version
     *   what the **project** calls its release; `""` when it declares none.
     *   **`Runtime.Version` is the runtime's** and is not this — showing the
     *   wrong one is what an About box does until it knows the difference
     */
    JS_SetPropertyStr(ctx, application, "Version",
                      JS_NewString(ctx, job->app_version));
    /* Directory
     *   the project directory, absolute. What a relative path in a project
     *   resolves against — an image a report draws, a document a viewer
     *   opens, a data file that ships with the application
     */
    JS_SetPropertyStr(ctx, application, "Directory",
                      JS_NewString(ctx, job->app_dir));
    /* ConfigDirectory
     *   `~/.config/<id>`, **created at startup**: the application's
     *   configuration -- what a person chose, kept apart from what the
     *   application made. [`Settings`](docs/reference/globals/Settings.md)
     *   writes there. On Windows it is `%LOCALAPPDATA%\<id>`, the same folder
     *   as `DataDirectory`, which is what GLib answers for both. Nothing of
     *   yours should go in the project directory, which is a thing people
     *   hand to each other
     */
    JS_SetPropertyStr(ctx, application, "ConfigDirectory",
                      JS_NewString(ctx, job->app_config));
    /* DataDirectory
     *   `~/.local/share/<id>`, **created at startup**: what the application
     *   makes and keeps -- a database, a saved document, a download -- as
     *   against what a person configured. On Windows `%LOCALAPPDATA%\<id>`,
     *   local and not roaming, since a database copied around with a profile
     *   is a database that breaks; in a Flatpak, the sandbox's own
     */
    JS_SetPropertyStr(ctx, application, "DataDirectory",
                      JS_NewString(ctx, job->app_data));
    /* CacheDirectory
     *   `~/.cache/<id>`, **created at startup**: what the application can
     *   throw away and make again -- thumbnails, a downloaded copy, an index.
     *   A backup skips it and a person short of space deletes it, so nothing
     *   that cannot be rebuilt goes here. On Windows `%LOCALAPPDATA%\<id>\Cache`,
     *   inside the application's own folder
     */
    JS_SetPropertyStr(ctx, application, "CacheDirectory",
                      JS_NewString(ctx, job->app_cache));
    /* Id
     *   from `project.btp`: the application's identity in reverse DNS —
     *   `io.github.you.App`. **Every project that runs declares one**, and a
     *   project without one, or with one that is not an application id, does
     *   not start. It is **one name in five places**: the window's own class
     *   (the runtime hands it to `GtkApplication` for Wayland and to the
     *   program name for X11's `WM_CLASS`), the `<id>` of the project's
     *   metainfo, the Flatpak app id, on Windows the process's AppUserModelID
     *   -- what the taskbar groups by and what a toast belongs to -- and the
     *   name of `ConfigDirectory`, `DataDirectory` and `CacheDirectory`.
     *   **Changing it leaves those folders behind** under the old name:
     *   nothing moves them
     */
    JS_SetPropertyStr(ctx, application, "Id", JS_NewString(ctx, job->app_id));
    /* Executable
     *   the `bintana` binary that is running this, so a project can re-invoke
     *   it — which is how the IDE runs a project and how the test runner runs
     *   the suites
     */
    JS_SetPropertyStr(ctx, application, "Executable",
                      JS_NewString(ctx, job->app_exe));
    JSValue args = JS_NewArray(ctx);
    for (int i = 0; job->app_args && job->app_args[i]; i++)
        JS_SetPropertyUint32(ctx, args, (uint32_t)i,
                             JS_NewString(ctx, job->app_args[i]));
    /* Arguments
     *   whatever followed the project directory on the command line, as an
     *   array
     */
    JS_SetPropertyStr(ctx, application, "Arguments", args);
    JS_SetPropertyStr(ctx, global, "Application", application);
    /* `Runtime.Version`, as the main thread's: the one member of `Runtime` a
     * worker has, since the rest asks about libraries and parts a task does
     * not load. */
    JSValue runtime = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, runtime, "Version", JS_NewString(ctx, BTA_VERSION_STRING));
    JS_SetPropertyStr(ctx, runtime, "Worker", JS_TRUE);
    JS_SetPropertyStr(ctx, global, "Runtime", runtime);
    bta_retire_properties(ctx, application, "Application");

    /*
     * The same list the two main hosts install, in worker mode. The real
     * files are the real ones -- `Decimal` rounds exactly as the main
     * thread's -- and the worker variants are chosen there: the blocking HTTP
     * verbs on this thread's session, a read-only `Environment`, and the
     * names that need the main loop refusing instead of missing. `Locale` is
     * whole and thread-local here, built from the language the application
     * had at `Start`.
     */
    bta_console_install(ctx, global, BTA_CONSOLE_WORKER,
                        job->app_dir, job->app_libs, job->language);

    /* Read-only process state: the same `Environment` without `Set` or the
     * `CurrentDirectory` setter, and `Exec` reduced to the blocking `Wait`
     * that has no source on the main loop. */
    bta_sys_env_readonly(ctx, global);
    task_exec_wait_only(ctx, global);
    /* What the host that started this worker owns: the graphical host's
     * `Bitmap`, `Probe` and `PdfDocument` (a header read and a dictionary: a
     * report sizing a logo on a thread) and the names `Tray` refuses with; the
     * core's `Bitmap` when its drawing module is loaded. */
    bta_task_worker_host(ctx, global);

    /* The plugins that promised a thread, in the place bta_plugins_load has on
     * the main thread: after the runtime's own globals, before rad.js and the
     * library's JavaScript that wraps them.  A refusal is this task's error. */
    if (!bta_plugins_task_init(ctx, global, job->plugins)) {
        JS_FreeValue(ctx, global);
        return false;
    }

    /* rad.js, the same one the main thread runs: Dictionary, Regex,
     * Stopwatch, Record, Field, Table and Namespace come from here, and
     * without it a worker would have no way to walk the keys of the plain
     * object a message is defined to be -- bta_close_hatches empties `Object`
     * and rad.js is what republishes the equivalent.  forms.js is the half
     * that is about widgets, and it is not evaluated here. */
    r = bta_prelude_run(ctx, BTA_PRELUDE_RAD);
    if (JS_IsException(r)) {
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, global);
        return false;
    }
    JS_FreeValue(ctx, r);

    /* `Settings` is rad.js's; read it here, but the setter would rewrite the
     * file from this runtime's cache and lose the main thread's changes. */
    task_settings_readonly(ctx, global);

    /* `Timer` is rad.js's, built on `setTimeout`, which would fire on the
     * main loop: taken away rather than inherited. The graphical names and
     * `Message` are the installer's refusing stubs, not missing names. */
    task_delete(ctx, global, "Timer");

    for (size_t i = 0; i < G_N_ELEMENTS(task_loopers); i++)
        task_refuse(ctx, global, task_loopers[i], task_no_loop, (int)i);

    JS_FreeValue(ctx, global);
    bta_close_hatches(ctx);
    return true;
}

/* ------------------------------------------------------------ the thread */

static int task_interrupt(JSContext *ctx, void *opaque)
{
    volatile gint *stop = opaque;
    (void)ctx;

    /* 1 is a request and not an abort: a worker that watches `Stopping` gets
     * to finish its sentence.  2 (timed out) and 3 (forced) are the ones that
     * end it where it stands. */
    return g_atomic_int_get(stop) >= 2;
}

/* The error out of an exception: the message, and the stack when there is one
 * -- the two halves Application.OnError takes, so a worker's failure reads
 * like any other uncaught one. */
static void task_exc_text(JSContext *ctx, char **msg, char **stack)
{
    JSValue     exc = JS_GetException(ctx);
    const char *s;

    /*
     * **An `Error` has a message and a stack; anything else is what it is.**
     * JavaScript lets a program `throw "boom"` or `throw { code: 7 }`, and
     * reading `.message` off those answered the literal `"undefined"` -- a
     * failure with no failure in it.  A thrown string is the sentence; an
     * object is its JSON when it has one, and `String` when it does not
     * (a cycle, a function, a converter that throws).  Only an `Error` carries
     * a stack, so everything else answers `""`.
     */
    if (JS_IsError(exc)) {
        JSValue m  = JS_GetPropertyStr(ctx, exc, "message");
        JSValue st = JS_GetPropertyStr(ctx, exc, "stack");

        s = JS_ToCString(ctx, m);
        *msg = g_strdup(s && *s ? s : "error");
        JS_FreeCString(ctx, s);
        s = JS_ToCString(ctx, st);
        *stack = g_strdup(s ? s : "");
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, m);
        JS_FreeValue(ctx, st);
    } else {
        JSValue json = JS_IsObject(exc) && !JS_IsFunction(ctx, exc)
                     ? JS_JSONStringify(ctx, exc, JS_UNDEFINED, JS_UNDEFINED)
                     : JS_UNDEFINED;

        if (JS_IsException(json)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            json = JS_UNDEFINED;
        }
        s = JS_ToCString(ctx, JS_IsUndefined(json) ? exc : json);
        if (!s) {
            /* A symbol, or something whose conversion threw: the failure to
             * describe the failure still has to leave nothing pending. */
            JS_FreeValue(ctx, JS_GetException(ctx));
            *msg = g_strdup("error");
        } else {
            *msg = g_strdup(*s ? s : "error");
            JS_FreeCString(ctx, s);
        }
        JS_FreeValue(ctx, json);
        *stack = g_strdup("");
    }
    JS_FreeValue(ctx, exc);
}

/* Whether the task was stopped, and if it was, its ending in those words,
 * which replace an error's.  The flag is the answer and not the timing: a stop
 * that landed between the last opcode and the return still counts, and a run
 * that saw `Stopping` and returned politely is still a cancelled run -- the
 * caller asked, and it stopped. */
static bool task_stopped(BtaTaskJob *job)
{
    gint stop = g_atomic_int_get(&job->stop);

    /*
     * A raised signal can be read before its handlers have run: `Cancel()`
     * sets the flag first and emits afterwards, and a `Run` waiting on
     * `this.Cancellable.Cancelled` can return in between -- before `stop` is
     * set.  Both signals are read: the shared one is set first, the job's own
     * as soon as the forward runs, and either is the same answer -- without
     * this, the run that stopped on the caller's token was reported as `Done`.
     */
    if (stop == 0 && ((job->cancel && g_cancellable_is_cancelled(job->cancel)) ||
                      (job->shared && g_cancellable_is_cancelled(job->shared))))
        stop = 1;
    if (stop == 0)
        return false;

    g_free(job->fail_msg);
    g_free(job->fail_stack);
    job->fail       = stop == 2 ? 3 : 2;
    job->fail_msg   = stop == 2
                    ? g_strdup_printf("Task: timed out after %ld ms", job->timeout_ms)
                    : g_strdup("Task: cancelled");
    job->fail_stack = g_strdup("");
    return true;
}

static gpointer task_thread(gpointer data)
{
    BtaTaskJob *job = data;
    JSRuntime  *rt;
    JSContext  *ctx;
    BtaTaskEnv  env = { 0 };
    JSValue     r, cls, inst, run, msg, ans;

    rt = JS_NewRuntime();
    if (!rt) {
        job->fail       = 1;
        job->fail_msg   = g_strdup("Task: the worker runtime would not start");
        job->fail_stack = g_strdup("");
        goto done;
    }
    /* The budget is bytes and buys levels -- the same numbers the main runtime
     * uses, since a worker walks the same shapes.  `JS_NewRuntime` records the
     * stack top of the thread that calls it, which is why this is here and not
     * in Start.  Well under the thread's 8 MB either way. */
#if defined(__SANITIZE_ADDRESS__)
    JS_SetMaxStackSize(rt, 6 * 1024 * 1024);
#else
    JS_SetMaxStackSize(rt, 2 * 1024 * 1024);
#endif
    ctx = bta_new_context(rt);
    if (!ctx) {
        job->fail       = 1;
        job->fail_msg   = g_strdup("Task: the worker context would not start");
        job->fail_stack = g_strdup("");
        JS_FreeRuntime(rt);
        goto done;
    }

    env.job = job;
    JS_SetRuntimeOpaque(rt, &env);
    /* Under `--debug`, the worker stops where the program does: its runtime
     * gets the debugger's hook before a line of the task has run. */
    bta_debug_worker(ctx, job->class_name);
    /* Listed before anything is evaluated: bta_task_is_worker is what the
     * widget constructor and Report ask, and both can be reached from the
     * first line of the file below. */
    g_mutex_lock(&task_lock);
    task_rts = g_list_prepend(task_rts, rt);
    g_mutex_unlock(&task_lock);
    JS_SetInterruptHandler(rt, task_interrupt, (void *)&job->stop);

    if (!task_build_worker(ctx, job)) {
        task_exc_text(ctx, &job->fail_msg, &job->fail_stack);
        job->fail = 1;
        goto unwind;
    }

    /* The task's file may be a module (bta_module.c), like any other, and
     * what it imports is the whole of what the worker loads besides it. */
    bta_modules_scope(ctx, job->app_dir, job->app_libs);
    bool is_module = false;
    r = bta_compile(ctx, job->file_text, strlen(job->file_text), job->file_path,
                    &is_module);
    JSModuleDef *module = NULL;
    if (!JS_IsException(r)) {
        if (is_module) {
            module = JS_VALUE_GET_PTR(r);
            r = bta_module_run(ctx, r, job->file_path) < 0 ? JS_EXCEPTION
                                                            : JS_UNDEFINED;
        } else
            r = JS_EvalFunction(ctx, r);
    }
    if (!JS_IsException(r) && bta_modules_check(ctx) < 0) {
        JS_FreeValue(ctx, r);
        r = JS_EXCEPTION;
    }
    if (JS_IsException(r)) {
        task_exc_text(ctx, &job->fail_msg, &job->fail_stack);
        job->fail = 1;
        JS_FreeValue(ctx, r);
        goto unwind;
    }
    JS_FreeValue(ctx, r);

    /* A top-level `class` lives in the global lexical scope and not on
     * globalThis -- the reason bta_lookup_global exists -- so the class is
     * looked up the way the runtime looks up a form's class.  A module is
     * asked for its own export first: what it imports may export a class of
     * the same name, and by name alone neither would answer. */
    cls = JS_UNDEFINED;
    if (module) {
        JSValue ns = JS_GetModuleNamespace(ctx, module);
        cls = JS_IsException(ns) ? ns : JS_GetPropertyStr(ctx, ns, job->class_name);
        if (!JS_IsException(ns))
            JS_FreeValue(ctx, ns);
    }
    if (JS_IsUndefined(cls))
        cls = bta_lookup_global(ctx, job->class_name);
    if (JS_IsException(cls)) {
        task_exc_text(ctx, &job->fail_msg, &job->fail_stack);
        job->fail = 1;
        goto unwind;
    }
    if (!JS_IsConstructor(ctx, cls)) {
        job->fail_msg   = g_strdup_printf("Task: '%s' is not a class",
                                          job->class_name);
        job->fail_stack = g_strdup("");
        job->fail       = 1;
        JS_FreeValue(ctx, cls);
        goto unwind;
    }
    inst = JS_CallConstructor(ctx, cls, 0, NULL);
    JS_FreeValue(ctx, cls);
    if (JS_IsException(inst)) {
        task_exc_text(ctx, &job->fail_msg, &job->fail_stack);
        job->fail = 1;
        goto unwind;
    }
    run = JS_GetPropertyStr(ctx, inst, "Run");
    if (!JS_IsFunction(ctx, run)) {
        job->fail_msg   = g_strdup_printf("Task: '%s' has no Run(msg)",
                                          job->class_name);
        job->fail_stack = g_strdup("");
        job->fail       = 1;
        JS_FreeValue(ctx, run);
        JS_FreeValue(ctx, inst);
        goto unwind;
    }
    msg = task_unpack(ctx, job->msg_json);
    if (JS_IsException(msg)) {
        task_exc_text(ctx, &job->fail_msg, &job->fail_stack);
        job->fail = 1;
        JS_FreeValue(ctx, run);
        JS_FreeValue(ctx, inst);
        goto unwind;
    }

    /*
     * **Ended before it began, `Run` is not called.**  A token raised before
     * `Start`, a `Stop()` or a `Timeout` while the file loaded: the ending is
     * already decided, and the run that used to follow did its whole work
     * -- a `Run` that wrote a file wrote it, 20 times in 20 -- and was then
     * reported cancelled.  `task_stopped` reads the same signals and gives the
     * ending its usual words.
     */
    bool    ended = g_atomic_int_get(&job->stop) != 0 ||
                    g_cancellable_is_cancelled(job->cancel) ||
                    (job->shared && g_cancellable_is_cancelled(job->shared));
    int64_t prof  = ended ? 0 : bta_profile_begin();

    ans = ended ? JS_UNDEFINED : JS_Call(ctx, run, inst, 1, (JSValueConst *)&msg);
    JS_FreeValue(ctx, msg);
    JS_FreeValue(ctx, run);
    JS_FreeValue(ctx, inst);

    /* The `Run` body, on its own thread: the mark the main-thread timeline
     * could never place, and the one a Task exists to move work onto. */
    if (prof)
        bta_profile_end(prof, "Task", job->class_name, "");

    if (task_stopped(job)) {
        JS_FreeValue(ctx, ans);
        goto unwind;
    }
    if (JS_IsException(ans)) {
        task_exc_text(ctx, &job->fail_msg, &job->fail_stack);
        job->fail = 1;
        goto unwind;
    }

    /* **`Run` with no `return` is a task that answers nothing**, which is the
     * ordinary JavaScript shape and not a message with an `undefined` in it.
     * The message check still refuses `undefined` in an object or an array;
     * this one becomes the `null` a `Done` handler already knows how to read. */
    if (JS_IsUndefined(ans)) {
        JS_FreeValue(ctx, ans);
        ans = JS_NULL;
    }
    job->result_json = task_pack(ctx, ans);
    JS_FreeValue(ctx, ans);
    if (!job->result_json) {
        task_exc_text(ctx, &job->fail_msg, &job->fail_stack);
        job->fail = 1;
    }

unwind:
    /* **A stop can land before `Run`**, while the file loads or the class is
     * built, and what fails there is whatever the interrupt cut short: a
     * `Timeout` was reported as the engine's "interrupted". */
    if (job->fail == 1)
        task_stopped(job);
    bta_debug_worker_done(ctx);
    g_mutex_lock(&task_lock);
    task_rts = g_list_remove(task_rts, rt);
    g_mutex_unlock(&task_lock);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    bta_modules_forget(ctx);

done:
    /*
     * The worker's catalogue is C memory of this thread and not of the runtime:
     * free it after the context, so a finalizer that somehow reaches `Locale`
     * still finds it, and before the thread ends.  Every path through this
     * function lands here, including the one where the runtime never started.
     */
    bta_locale_cleanup();

    /* Said before the idle source, so teardown's bounded wait ends as soon as
     * the runtime is gone rather than when the loop gets around to it. */
    g_mutex_lock(&task_lock);
    job->ended = true;
    g_cond_broadcast(&task_ended);
    g_mutex_unlock(&task_lock);

    /*
     * Last: the main thread joins, drains and answers from here.
     *
     * An idle source and not `g_main_context_invoke`: with no loop running an
     * invoke dispatches synchronously **in the caller**, so a task that
     * finished between `Main` returning and the console loop starting had its
     * delivery run on its own thread, which then joined itself and hung
     * forever -- green in every suite run, because the loop is always up
     * there, and a hang in the one program that quit early.  An idle source
     * simply waits for a loop that may still start, and teardown joins what
     * never got delivered.
     */
    g_idle_add_full(G_PRIORITY_DEFAULT, task_deliver, task_job_ref(job),
                    task_job_unref);
    return NULL;
}

/* ------------------------------------------------------------- delivery */

/* Call one handler, the way Exec calls its line callbacks: an exception is
 * reported where it was raised and the run goes on. */
static void task_emit(JSContext *ctx, JSValueConst self, const char *handler,
                      int argc, JSValueConst *argv)
{
    JSValue fn = JS_GetPropertyStr(ctx, self, handler);

    if (JS_IsFunction(ctx, fn)) {
        JSValue r = JS_Call(ctx, fn, self, argc, argv);

        if (JS_IsException(r))
            bta_dump_error(ctx);
        JS_FreeValue(ctx, r);
    }
    JS_FreeValue(ctx, fn);
}

/*
 * How long one turn of the loop spends on reports, and how many may wait.
 *
 * The pump used to empty the queue, and a worker that reports faster than
 * `Progress` runs never let it: no timer, no paint, and not the task's own
 * `Timeout`, which is a source of the same loop. So a turn is a slice, and past
 * the limit `Report` waits -- **a moment each and not until there is room**,
 * since the main thread may be the one waiting on this worker, for a `Lock` it
 * holds.
 */
#define TASK_PUMP_SLICE   (8 * G_TIME_SPAN_MILLISECOND)
#define TASK_REPORTS_MAX  10000
#define TASK_REPORT_WAIT  (10 * G_TIME_SPAN_MILLISECOND)

/* Drain queued progress reports, in order, for one slice: whether some are
 * left.  A report with no Progress handler
 * is dropped -- an event nobody handles is an event that never happened,
 * which is also what the main side does with a Click nobody wrote. */
static bool task_pump(JSContext *ctx, BtaTaskJob *job)
{
    gint64 until = g_get_monotonic_time() + TASK_PUMP_SLICE;

    for (;;) {
        char   *json;
        JSValue v;

        g_mutex_lock(&task_lock);
        json = g_queue_pop_head(job->reports);
        if (!json)
            job->drain_queued = false;
        else if (g_queue_get_length(job->reports) == TASK_REPORTS_MAX / 2)
            g_cond_broadcast(&task_room);
        g_mutex_unlock(&task_lock);
        if (!json)
            return false;

        v = task_unpack(ctx, json);
        g_free(json);
        if (JS_IsException(v)) {
            bta_dump_error(ctx);
            continue;
        }
        task_emit(ctx, job->self, "Progress", 1, (JSValueConst *)&v);
        JS_FreeValue(ctx, v);
        if (g_get_monotonic_time() >= until)
            return true;           /* `drain_queued` stays: the caller comes back */
    }
}

static gboolean task_deliver(gpointer data)
{
    BtaTaskJob *job = data;
    bool        dead;

    /* The guardrail for the hang described in task_thread: if this ever ran
     * anywhere but the main thread, the join below would be a self-join. */
    if (!task_on_main())
        return G_SOURCE_REMOVE;

    /* Every report comes before the ending, and a long tail of them comes a
     * slice at a time: the task is still listed, and running, until then. */
    g_mutex_lock(&task_lock);
    dead = job->dead;
    g_mutex_unlock(&task_lock);
    if (!dead && task_pump(job->ctx, job)) {
        g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, task_deliver, task_job_ref(job),
                        task_job_unref);
        return G_SOURCE_REMOVE;
    }

    g_mutex_lock(&task_lock);
    dead = job->dead;
    task_jobs = g_list_remove(task_jobs, job);
    g_mutex_unlock(&task_lock);

    /*
     * The thread packed everything before invoking: joining only collects.
     *
     * Guarded, because this source can still be queued when teardown reaches
     * the same job: `bta_task_cleanup` joins it, clears these, drops the live
     * reference and moves on, and the job stays alive on this source's own
     * reference until the source is dispatched or destroyed.  Everything below
     * is then already done, and doing it twice would join a joined thread and
     * remove source ids that no longer exist.
     */
    if (job->thread) {
        g_thread_join(job->thread);
        job->thread = NULL;
    }
    if (job->timeout_src) {
        g_source_remove(job->timeout_src);
        job->timeout_src = 0;
    }
    if (job->force_src) {
        g_source_remove(job->force_src);
        job->force_src = 0;
    }
    if (!dead) {
        JS_SetPropertyStr(job->ctx, job->self, "Running", JS_FALSE);
        if (job->fail == 0) {
            JSValue v = task_unpack(job->ctx,
                                    job->result_json ? job->result_json : "null");

            if (JS_IsException(v)) {
                bta_dump_error(job->ctx);
            } else {
                task_emit(job->ctx, job->self, "Done", 1, (JSValueConst *)&v);
                JS_FreeValue(job->ctx, v);
            }
        } else {
            JSValue msg   = JS_NewString(job->ctx,
                                         job->fail_msg ? job->fail_msg : "error");
            JSValue stack = JS_NewString(job->ctx,
                                         job->fail_stack ? job->fail_stack : "");
            JSValue args[2] = { msg, stack };

            /* Which ending it was, said as a flag rather than in a sentence
             * the caller would have to match on. */
            if (job->fail == 3)
                JS_SetPropertyStr(job->ctx, job->self, "TimedOut", JS_TRUE);
            if (job->fail == 2)
                JS_SetPropertyStr(job->ctx, job->self, "Cancelled", JS_TRUE);
            task_emit(job->ctx, job->self, "Error", 2, (JSValueConst *)args);
            JS_FreeValue(job->ctx, msg);
            JS_FreeValue(job->ctx, stack);
        }
        JS_FreeValue(job->ctx, job->self);
        job->self = JS_UNDEFINED;
        bta_drain_jobs(JS_GetRuntime(job->ctx));
        /*
         * The live reference, and only on this branch: `dead` means teardown
         * took the job off `task_jobs` and has already dropped it.  What is
         * left after this is whatever the still-queued sources hold, including
         * this one -- released by the GDestroyNotify when it is destroyed.
         */
        task_job_unref(job);
    }
    return G_SOURCE_REMOVE;
}

/* One of these is queued per *batch* and not per report: a second source would
 * find nothing, and a hundred thousand reports would be a hundred thousand
 * GSources allocated to do nothing.  The flag is cleared by the pump when it
 * finds the queue empty, under the same lock that guards it.
 *
 * What a slice leaves is taken up at idle priority, **below the frame clock**:
 * a source that is always ready at the default one starves the painting. */
static gboolean task_progress_drain(gpointer data)
{
    BtaTaskJob *job = data;
    bool        live;

    g_mutex_lock(&task_lock);
    live = task_find_locked(job->self) != NULL && !job->dead;
    g_mutex_unlock(&task_lock);
    if (live && task_on_main() && task_pump(job->ctx, job))
        g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, task_progress_drain,
                        task_job_ref(job), task_job_unref);
    return G_SOURCE_REMOVE;
}

static gboolean task_timeout(gpointer data)
{
    BtaTaskJob *job = data;

    g_mutex_lock(&task_lock);
    if (task_find_locked(job->self) && !job->dead) {
        job->timeout_src = 0;
        g_atomic_int_set(&job->stop, 2);
        task_end_now(job);
    }
    g_mutex_unlock(&task_lock);
    return G_SOURCE_REMOVE;
}

/* The second stage of a Stop: the worker was asked and did not go, so now it
 * is ended where it stands.  `Exec`'s `on_exec_force`, with a flag where that
 * one has a signal. */
static gboolean task_force(gpointer data)
{
    BtaTaskJob *job = data;

    g_mutex_lock(&task_lock);
    if (task_find_locked(job->self) && !job->dead) {
        job->force_src = 0;
        g_atomic_int_set(&job->stop, 3);
        task_end_now(job);
    }
    g_mutex_unlock(&task_lock);
    return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------- the verbs */

static bool task_opt_timeout(JSContext *ctx, JSValueConst opts, long *out)
{
    JSValue t = JS_GetPropertyStr(ctx, opts, "Timeout");
    double  ms = 0;

    *out = 0;
    if (!JS_IsUndefined(t) && !JS_IsNull(t)) {
        if (!JS_IsNumber(t)) {
            JS_ThrowTypeError(ctx, "Task: Timeout is milliseconds, a number");
            JS_FreeValue(ctx, t);
            return false;
        }
        JS_ToFloat64(ctx, &ms, t);
        *out = ms <= 0 ? 0 : ms >= (double)G_MAXUINT ? G_MAXUINT : (long)ms;
    }
    JS_FreeValue(ctx, t);
    return true;
}

static JSValue task_start(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    JSValue     started;
    bool        was;
    long        timeout = 0;
    JSValue     ctor, name;
    const char *s;
    char       *class_name, *text, *path;
    char       *found;
    size_t      len = 0;
    BtaApp     *app;
    BtaTaskJob *job;
    char       *msg_json;
    GCancellable *given = NULL;

    if (bta_task_is_worker(ctx))
        return JS_ThrowTypeError(ctx, "Task: a task cannot start another task");

    /* The host's word before a worker exists, on this, the main thread: the
     * console host loads its drawing module here, so the classes a worker
     * registers are numbered by this runtime first (bta_headless.c). */
    bta_task_starting(ctx);

    started = JS_GetPropertyStr(ctx, this_val, "__started");
    was = JS_ToBool(ctx, started);
    JS_FreeValue(ctx, started);
    if (was)
        return JS_ThrowTypeError(ctx, "Task: a Task runs once -- start a new "
                                      "one for the next job");
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Task.Start needs the message to send");
    /* `Start(msg, [options], [cancellable])`: the token is the last argument. */
    if (!bta_cancellable_arg(ctx, &argc, argv, 1, "Task.Start", &given))
        return JS_EXCEPTION;
    if (argc > 1 && !bta_cancellable_not_option(ctx, argv[1], "Task.Start"))
        return JS_EXCEPTION;
    if (argc > 1 && !bta_options_refuse(ctx, argv[1], "Task", "Start"))
        return JS_EXCEPTION;
    if (argc > 1 && !task_opt_timeout(ctx, argv[1], &timeout))
        return JS_EXCEPTION;

    if (task_limit > 0) {
        g_mutex_lock(&task_lock);
        guint live = g_list_length(task_jobs);
        g_mutex_unlock(&task_lock);
        if (live >= (guint)task_limit)
            return JS_ThrowRangeError(ctx, "Task: %u tasks are already running "
                                           "-- Task.Limit is %d; wait for an "
                                           "answer or raise it", live, task_limit);
    }

    ctor = JS_GetPropertyStr(ctx, this_val, "constructor");
    name = JS_GetPropertyStr(ctx, ctor, "name");
    s = JS_ToCString(ctx, name);
    class_name = g_strdup(s ? s : "");
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, name);

    app   = bta_current_app();
    found = task_file(ctx, app, ctor, class_name);
    JS_FreeValue(ctx, ctor);
    if (!found) {
        JSValue r = JS_ThrowTypeError(ctx, "Task: cannot find task class '%s'",
                                      class_name);
        g_free(class_name);
        return r;
    }
    if (!*found) {
        JSValue r = JS_ThrowTypeError(ctx, "Task: more than one file declares "
                                           "'%s'", class_name);
        g_free(class_name);
        g_free(found);
        return r;
    }
    text = bta_read_file(found, &len);
    path = g_canonicalize_filename(found, NULL);   /* a module's name */
    g_free(found);
    if (!text) {
        JSValue r = JS_ThrowTypeError(ctx, "Task: cannot read %s", path);
        g_free(class_name);
        g_free(path);
        return r;
    }

    msg_json = task_pack(ctx, argv[0]);
    if (!msg_json) {
        g_free(class_name);
        g_free(path);
        g_free(text);
        return JS_EXCEPTION;
    }

    job = g_new0(BtaTaskJob, 1);
    job->refs       = 1;        /* the live one; sources take their own */
    job->ctx        = ctx;
    job->self       = JS_DupValue(ctx, this_val);
    job->reports    = g_queue_new();
    /* The job's own signal, always: `Stop`, `Timeout` and `KillAfter` raise
     * it, and a shared token only forwards into it.  Raising the shared one
     * stops every task linked to it; stopping one task must not raise it, or
     * one task's timeout ends its siblings and reads as a Cancel nobody made. */
    job->cancel     = g_cancellable_new();
    job->hard       = g_cancellable_new();
    job->shared     = given ? g_object_ref(given) : NULL;
    job->shared_link = bta_cancellable_link(given, job->cancel);
    job->cancel_link = g_cancellable_connect(job->cancel,
                                             G_CALLBACK(task_cancelled),
                                             job, NULL);
    job->class_name = class_name;
    job->file_text  = text;
    job->file_path  = path;
    job->msg_json   = msg_json;
    job->language   = g_strdup(bta_locale_language());
    job->timeout_ms = timeout;
    if (app) {
        char *exe = bta_exe_path();

        job->app_name    = g_strdup(app->name);
        job->app_version = g_strdup(app->version);
        job->app_dir     = g_strdup(app->dir);
        job->app_libs    = g_ptr_array_new_with_free_func(g_free);
        for (guint i = 0; app->libs && i < app->libs->len; i++)
            g_ptr_array_add(job->app_libs, g_strdup(app->libs->pdata[i]));
        /* The native halves that promised a thread (BTA_PLUGIN_WORKER_SAFE),
         * chosen here, on the main thread, out of what boot loaded. */
        job->plugins     = bta_plugins_for_tasks(app);
        /* The main thread made both at startup (`bta_app_dir`); the worker
         * is told the same paths, not given a second rule for them. */
        const char *id = app->id ? app->id : "";
        job->app_config  = g_build_filename(g_get_user_config_dir(), id, NULL);
        job->app_data    = g_build_filename(g_get_user_data_dir(), id, NULL);
        job->app_cache   = bta_app_cache_path(id);
        job->app_id      = g_strdup(id);
        job->app_exe     = exe ? exe : g_strdup("");
        if (app->args) {
            int n = 0;

            while (app->args[n])
                n++;
            job->app_args = g_new0(char *, n + 1);
            for (int i = 0; i < n; i++)
                job->app_args[i] = g_strdup(app->args[i]);
        }
    } else {
        job->app_name    = g_strdup("");
        job->app_version = g_strdup("");
        job->app_dir     = g_strdup("");
        job->app_config  = g_strdup("");
        job->app_data    = g_strdup("");
        job->app_cache   = g_strdup("");
        job->app_id      = g_strdup("");
        job->app_exe     = g_strdup("");
    }

    JS_SetPropertyStr(ctx, this_val, "__started", JS_TRUE);
    JS_SetPropertyStr(ctx, this_val, "Running", JS_TRUE);

    g_mutex_lock(&task_lock);
    task_jobs = g_list_prepend(task_jobs, job);
    g_mutex_unlock(&task_lock);

    job->thread = g_thread_new("bta-task", task_thread, job);
    if (timeout > 0)
        job->timeout_src = g_timeout_add((guint)timeout, task_timeout, job);
    return JS_DupValue(ctx, this_val);
}

/* `KillAfter`, in milliseconds: how long a stop waits to be honoured before it
 * stops asking.  The same name, the same default and the same two stages as
 * `Exec`'s guard, because it is the same bargain -- and `0` means force at
 * once, which is what this used to do always. */
#define TASK_KILL_AFTER 5000

static JSValue task_stop(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    BtaTaskJob *job;
    bool        running = false;
    double      after = TASK_KILL_AFTER;

    /* In a worker, stopping is suicide with an answer: `Run` returning is how
     * a task stops itself, and `this.Stopping` is how it knows to. */
    if (bta_task_is_worker(ctx))
        return JS_ThrowTypeError(ctx, "Task: a task stops itself by returning "
                                      "-- read this.Stopping and come back");

    if (argc > 0 && !bta_options_refuse(ctx, argv[0], "Task", "Stop"))
        return JS_EXCEPTION;

    if (argc > 0 && JS_IsObject(argv[0])) {
        JSValue v = JS_GetPropertyStr(ctx, argv[0], "KillAfter");

        if (!JS_IsUndefined(v) && !JS_IsNull(v)) {
            if (!JS_IsNumber(v)) {
                JS_FreeValue(ctx, v);
                return JS_ThrowTypeError(ctx, "Task: KillAfter is "
                                              "milliseconds, a number");
            }
            JS_ToFloat64(ctx, &after, v);
            if (after < 0)
                after = 0;
            if (after > (double)G_MAXUINT)
                after = (double)G_MAXUINT;
        }
        JS_FreeValue(ctx, v);
    }

    g_mutex_lock(&task_lock);
    job = task_find_locked(this_val);
    int asked = job && !job->dead ? g_atomic_int_get(&job->stop) : 0;

    if (job && !job->dead && asked <= 1) {
        /*
         * **Asked, not ended.**  The flag the worker reads goes up here and
         * the interrupt handler leaves it alone, so a `Run` that watches
         * `Stopping` can `Report` what it has and return -- the nine subtrees
         * it already measured arrive instead of being thrown away.  A `Run`
         * that does not watch is ended by task_force, so `Stop()` still means
         * the run ends; what it stopped meaning is *ends this instant*.
         */
        g_atomic_int_set(&job->stop, 1);
        /* A native call can not see the flag between two opcodes; the
         * job's signal is what reaches one that is blocked -- but only a call
         * `Run` handed `this.Cancellable` to.  What `Run` calls without it,
         * winding down after `Stopping`, is left to finish. */
        if (job->cancel)
            g_cancellable_cancel(job->cancel);
        /*
         * **Asked already is not ended already.**  A `Cancellable` asks and
         * arms no second stage, so a `Stop` after it found the flag up and did
         * nothing at all: a `Run` that does not watch went on for ever. And a
         * second `Stop` brings the end closer, never further: `Stop()` and
         * then `Stop({ KillAfter: 0 })` is somebody done waiting.
         */
        gint64 due = g_get_monotonic_time() + (gint64)(after * 1000);

        if (after <= 0) {
            g_atomic_int_set(&job->stop, 3);
            task_end_now(job);              /* `KillAfter: 0` insists at once */
        } else if (!job->force_src || due < job->force_at) {
            if (job->force_src)
                g_source_remove(job->force_src);
            job->force_src = g_timeout_add((guint)after, task_force, job);
            job->force_at  = due;
        }
        running = true;
    } else if (job && !job->dead) {
        running = true;                     /* being ended: there is a job here */
    }
    g_mutex_unlock(&task_lock);
    return JS_NewBool(ctx, running);
}

/*
 * `this.Stopping` inside `Run`, and `t.Stopping` on the handle.
 *
 * **A worker could be stopped and never told.**  `Stop()` used to raise a flag
 * the interrupt handler read at once, which ended the run where it stood -- so
 * a job that had measured nine subtrees out of ten lost all nine.  Every
 * environment with threads answers this the same way and makes it the central
 * idiom: Delphi's `while not Terminated`, BackgroundWorker's
 * `if (worker.CancellationPending)`, Qt's `promise.isCanceled()`.
 *
 * It does not change what the ending *is*: a run that saw the flag and
 * returned still answers `Error` with `Cancelled` set, because the caller
 * asked it to stop and it stopped.  What changes is how much of the work
 * survives -- whatever it managed to `Report` on the way out.
 */
static JSValue task_get_stopping(JSContext *ctx, JSValueConst this_val)
{
    BtaTaskEnv *env = task_env(ctx);
    bool        stopping;

    if (env)
        return JS_NewBool(ctx, g_atomic_int_get(&env->job->stop) != 0);

    /* On the handle it answers the same question from the other end: asked to
     * stop, and not yet ended.  A job that is gone was not asked. */
    g_mutex_lock(&task_lock);
    {
        BtaTaskJob *job = task_find_locked(this_val);

        stopping = job && g_atomic_int_get(&job->stop) != 0;
    }
    g_mutex_unlock(&task_lock);
    return JS_NewBool(ctx, stopping);
}

static JSValue task_report(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    BtaTaskEnv *env = task_env(ctx);
    char       *json;
    bool        queue;

    /* On a proxy this is the worker's voice arriving at the wrong end. */
    if (!env)
        return JS_ThrowTypeError(ctx, "Task.Report runs inside the worker -- "
                                      "call it from Run, read it as Progress");
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Task.Report needs the value to send");

    json = task_pack(ctx, argv[0]);
    if (!json)
        return JS_EXCEPTION;

    g_mutex_lock(&task_lock);
    if (g_queue_get_length(env->job->reports) >= TASK_REPORTS_MAX &&
        !env->job->dead && !g_atomic_int_get(&env->job->stop))
        g_cond_wait_until(&task_room, &task_lock,
                          g_get_monotonic_time() + TASK_REPORT_WAIT);
    g_queue_push_tail(env->job->reports, json);
    queue = !env->job->drain_queued;
    env->job->drain_queued = true;
    g_mutex_unlock(&task_lock);
    if (queue)
        g_idle_add_full(G_PRIORITY_DEFAULT, task_progress_drain,
                        task_job_ref(env->job), task_job_unref);
    return JS_UNDEFINED;
}

/*
 * How long teardown waits for a worker that will not come back.
 *
 * A forced stop reaches JS at the next opcode, which is immediate; this budget
 * is for the other case -- a thread inside a native call that never returns, a
 * filesystem that stopped answering.  Long enough that a real ending is never
 * cut short, short enough that a program still closes.
 */
#define TASK_JOIN_GRACE (2 * G_TIME_SPAN_SECOND)

void bta_task_cleanup(void)
{
    GList *jobs;
    guint  adrift = 0;

    g_mutex_lock(&task_lock);
    jobs = task_jobs;
    task_jobs = NULL;
    for (GList *l = jobs; l; l = l->next)
        ((BtaTaskJob *)l->data)->dead = true;
    g_mutex_unlock(&task_lock);

    /* Forced outright and all at once: teardown has no time to ask politely,
     * and asking N threads one at a time would serialise N waits that could
     * have overlapped. */
    /* Both signals too: the flag reaches JavaScript between two opcodes and
     * nothing in C, so a `Run` blocked in `Exec.Wait` -- even one handed its
     * token -- waited out the grace and was cast adrift with its child still
     * running. */
    for (GList *l = jobs; l; l = l->next) {
        g_atomic_int_set(&((BtaTaskJob *)l->data)->stop, 3);
        task_end_now(l->data);
    }

    for (GList *l = jobs; l; l = l->next) {
        BtaTaskJob *job = l->data;
        gint64      deadline = g_get_monotonic_time() + TASK_JOIN_GRACE;
        bool        ended;

        /*
         * **A bounded join, because `g_thread_join` has no bounded form.**
         * The interrupt aborts worker JS promptly and this ends at once; what
         * it is here for is the thread blocked in native code, which no flag
         * reaches -- a thread cannot be shot the way a child can, and every
         * runtime that offered to (`Thread.Abort`, `Thread.stop`,
         * `pthread_cancel`) withdrew it.  So the wait has an end, and a thread
         * still running when it passes is **cast adrift rather than joined**:
         * its live reference is deliberately never dropped, because the one
         * thing worse than leaking it on the last line before exit is freeing
         * memory a live thread still writes to.
         */
        g_mutex_lock(&task_lock);
        while (!job->ended)
            if (!g_cond_wait_until(&task_ended, &task_lock, deadline))
                break;
        ended = job->ended;
        g_mutex_unlock(&task_lock);

        if (!ended) {
            /*
             * The *job* stays unfreed, as the note above says.  The **proxy**
             * does not: it is a JSValue of the main context, held by no
             * JavaScript scope, and only the delivery paths on this thread ever
             * read it -- the worker touches `env->job` and never `job->self`.
             * Leaving it alive is what left the object on `gc_obj_list`, so the
             * process printed *closing anyway* and then aborted in
             * `JS_FreeRuntime`'s assertion two lines later.
             */
            JS_FreeValue(job->ctx, job->self);
            job->self = JS_UNDEFINED;
            adrift++;
            continue;
        }
        /*
         * Cleared as they go, because this job's `task_deliver` may still be
         * queued -- the worker attaches it after saying `ended`, which is what
         * this loop waited for -- and would otherwise join a joined thread and
         * remove two source ids that are already gone.  The job survives until
         * that source is dispatched or destroyed, on the reference the source
         * itself holds.
         */
        g_thread_join(job->thread);
        job->thread = NULL;
        if (job->timeout_src) {
            g_source_remove(job->timeout_src);
            job->timeout_src = 0;
        }
        if (job->force_src) {
            g_source_remove(job->force_src);
            job->force_src = 0;
        }
        JS_FreeValue(job->ctx, job->self);
        job->self = JS_UNDEFINED;
        task_job_unref(job);        /* the live reference */
    }
    g_list_free(jobs);

    /* Said out loud: a program that closes while something of it is still
     * running should not do so silently, and the sentence names the shape of
     * the cause rather than blaming the task. */
    if (adrift)
        fprintf(stderr, "bintana: %u task%s still inside a native call at exit "
                        "(a filesystem that stopped answering, most likely); "
                        "closing anyway\n",
                adrift, adrift == 1 ? "" : "s");
    task_adrift_count = adrift;
}
