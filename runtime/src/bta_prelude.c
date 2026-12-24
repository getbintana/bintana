/*
 * The prelude, compiled when Bintana was built (tools/compile_prelude.c).
 *
 * Compiling rad.js took 8 ms of the 11.5 an empty `Task` lasted, since each one
 * has a runtime of its own, and loading it takes half of one.  The bytecode is
 * trusted because it is part of the binary; nothing else is loaded this way.
 */
#include "bta.h"
#include "bta_prelude_code.h"

JSValue bta_prelude_run(JSContext *ctx, BtaPrelude which)
{
    JSValue code = which == BTA_PRELUDE_FORMS
        ? JS_ReadObject(ctx, bta_forms_code, sizeof(bta_forms_code),
                        JS_READ_OBJ_BYTECODE)
        : JS_ReadObject(ctx, bta_rad_code, sizeof(bta_rad_code),
                        JS_READ_OBJ_BYTECODE);

    return JS_IsException(code) ? code : JS_EvalFunction(ctx, code);
}
