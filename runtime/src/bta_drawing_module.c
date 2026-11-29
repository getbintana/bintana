/*
 * The drawing part's entry: the document half of `bta_paint.c` and
 * `bta_bitmap.c`, built as a loadable object so the core can leave cairo,
 * Pango and GdkPixbuf out of its link.
 *
 * A runtime part (bta.h, "runtime parts"), not a plugin: it shares the
 * runtime's headers and resolves its symbols from the core (`--export-dynamic`,
 * and the core's import library on Windows); it is rebuilt with the runtime,
 * and the table below is what the loader checks.
 *
 * The core loads it when a program first touches what it brings, or at the
 * start for a project whose `uses` names `drawing` -- never for `--version`
 * or `check`. The graphical host links these files and has no use for it.
 */
#include "bta.h"

#include <gmodule.h>

static bool drawing_init(JSContext *ctx, JSValue global)
{
    bta_bitmap_init(ctx, global);
    bta_painter_init(ctx, global);
    bta_metrics_init(ctx, global);
    bta_drawing_init(ctx, global);
    return true;
}

/* A `Task` worker's share: `Bitmap` alone, as a worker in the graphical host
 * gets it. `Painter`, `Text`'s measurements and `Drawing` stay off worker
 * threads in both hosts (docs/notes/task-threads.md). */
static bool drawing_worker_init(JSContext *ctx, JSValue global)
{
    bta_bitmap_init(ctx, global);
    return true;
}

static const BtaPart drawing_part = {
    .abi         = BTA_PART_ABI,
    .name        = "drawing",
    .host        = "core",
    .version     = BTA_VERSION_STRING,
    .init        = drawing_init,
    .worker_init = drawing_worker_init,
};

G_MODULE_EXPORT const BtaPart *bta_part_entry(void);

G_MODULE_EXPORT const BtaPart *bta_part_entry(void)
{
    return &drawing_part;
}
