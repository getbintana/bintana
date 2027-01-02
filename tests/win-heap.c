/* A use after free, on purpose: what `.github/workflows/windows-ide.yml` faults
 * first, to know that the report of `win-freelog.c` names who freed a block.
 * Without page heap it reads the old memory and ends with 0. */
#include <gio/gio.h>
#include <stdio.h>

static void __attribute__((noinline)) the_one_who_frees(gpointer block)
{
    g_free(block);
}

/* The block stays in a register while what it holds is followed. */
static gpointer __attribute__((noinline)) follow(gpointer **block)
{
    return **block;
}

int main(void)
{
    /* What makes GIO load its modules, `win-freelog` among them. */
    g_vfs_get_default();
    gpointer *block = g_malloc(400);
    block[0] = &block[1];
    block[1] = NULL;
    the_one_who_frees(block);
    printf("read %p from freed memory and nothing happened\n", follow((gpointer **) block));
    return 0;
}
