/* A use after free, on purpose: what `.github/workflows/windows-ide.yml` faults
 * first, to know that page heap is on and that the report says who freed it.
 * Without page heap it reads the old memory and ends with 0. */
#include <glib.h>
#include <stdio.h>

static void __attribute__((noinline)) the_one_who_frees(gpointer block)
{
    g_free(block);
}

int main(void)
{
    volatile int *block = g_malloc(400);
    block[0] = 7;
    the_one_who_frees((gpointer) block);
    printf("read %d from freed memory and nothing happened\n", block[0]);
    return 0;
}
