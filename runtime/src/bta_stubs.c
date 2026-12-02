/*
 * A global this host cannot install, refusing by member.
 *
 * `Dialog` and `Printer` in the console core, `Keyring` and `Desktop` in a
 * `Task`, and every drawing name before its part loads are names a program may
 * write: `Runtime.Globals()` lists them, and `check` must not call them
 * undeclared. What they cannot do is answer. The member list is the generated
 * `bta_stub_members` -- the same signatures `Widget.Members` publishes -- so a
 * verb added beside its C entry is refused here without a second list, and the
 * sentence names the member that was called and what its host needs.
 */
#include "bta.h"
#include "bta_stub_members.h"

static JSValue stub_refuse(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv, int magic,
                           JSValueConst *data)
{
    const char *who = JS_ToCString(ctx, data[0]);
    const char *why = JS_ToCString(ctx, data[1]);
    JSValue     e   = JS_ThrowTypeError(ctx, "%s: %s", who ? who : "this verb",
                                        why ? why : "this host cannot answer it");

    if (who) JS_FreeCString(ctx, who);
    if (why) JS_FreeCString(ctx, why);
    return e;
}

/* One member: a method that refuses, or a property whose getter and setter
 * do. `function data` carries `Owner.Member` and the reason, so the names are
 * the signatures' and not a list written twice here. */
static void stub_member(JSContext *ctx, JSValue obj, const char *owner,
                        const BtaStubMember *m, const char *why)
{
    char   *who  = g_strdup_printf("%s.%s", owner, m->member);
    JSValue data[2] = { JS_NewString(ctx, who), JS_NewString(ctx, why) };
    JSValue get  = JS_NewCFunctionData(ctx, stub_refuse, 0, 0, 2, data);
    JSValue set  = m->property
                 ? JS_NewCFunctionData(ctx, stub_refuse, 1, 0, 2, data)
                 : JS_UNDEFINED;

    JS_FreeValue(ctx, data[0]);
    JS_FreeValue(ctx, data[1]);
    g_free(who);

    if (m->property) {
        JSAtom atom = JS_NewAtom(ctx, m->member);

        JS_DefinePropertyGetSet(ctx, obj, atom, get, set,
                                JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
        JS_FreeAtom(ctx, atom);
    } else {
        JS_SetPropertyStr(ctx, obj, m->member, get);
    }
}

void bta_stub_global(JSContext *ctx, JSValueConst global, const char *owner,
                     const char *why)
{
    JSValue obj = JS_NewObject(ctx);

    for (size_t i = 0; i < G_N_ELEMENTS(bta_stub_members); i++)
        if (g_str_equal(bta_stub_members[i].owner, owner))
            stub_member(ctx, obj, owner, &bta_stub_members[i], why);

    JS_SetPropertyStr(ctx, global, owner, obj);
}
