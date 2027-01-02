/* Who freed it: a library that writes down the stack of every `free`, and when
 * the program faults, says which freed block each register points into.
 *
 * Loaded by GIO from GIO_EXTRA_MODULES, so the program is the one that ships.
 * BTA_FREELOG is the file the report goes to; without it this does nothing.
 * BTA_FREELOG_HOLD=1 also fills a freed block with 0xDD and keeps it a while,
 * which is page heap for where there is none (Wine).
 *
 *   gcc -O1 -shared tests/win-freelog.c -o build/freelog/freelog.dll */
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RING   (1 << 19)
#define FRAMES 20

typedef struct {
    char         *block;
    size_t        size;
    LONG64        turn;
    unsigned long thread;
    int           held;
    void         *stack[FRAMES];
} Freed;

static Freed          *ring;
static volatile LONG64 turns;
static volatile LONG   reports;
static int             hold;
static char            path[MAX_PATH];
static void  (*real_free)(void *);
static void *(*real_realloc)(void *, size_t);
static size_t (*real_size)(void *);

static void write_down(char *block, size_t size, int held)
{
    LONG64 turn = InterlockedIncrement64(&turns);
    Freed *slot = &ring[turn & (RING - 1)];
    char  *old  = slot->held ? slot->block : NULL;

    slot->block  = block;
    slot->size   = size;
    slot->turn   = turn;
    slot->thread = GetCurrentThreadId();
    slot->held   = held;
    memset(slot->stack, 0, sizeof slot->stack);
    RtlCaptureStackBackTrace(0, FRAMES, slot->stack, NULL);
    if (old)
        real_free(old);
}

static void our_free(void *block)
{
    if (!block)
        return;
    size_t size = real_size(block);
    if (hold)
        memset(block, 0xDD, size);
    write_down(block, size, hold);
    if (!hold)
        real_free(block);
}

static void *our_realloc(void *block, size_t size)
{
    size_t before = block ? real_size(block) : 0;
    void  *now    = real_realloc(block, size);
    if (block && now != block && (now || !size))
        write_down(block, before, 0);
    return now;
}

/* One import of a module, if it is the C runtime's: others free elsewhere. */
static void divert(char *base, void *from, void *to)
{
    IMAGE_NT_HEADERS     *nt  = (void *) (base + ((IMAGE_DOS_HEADER *) base)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir->Size)
        return;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (void *) (base + dir->VirtualAddress); d->Name; d++)
        for (void **at = (void **) (base + d->FirstThunk); *at; at++)
            if (*at == from) {
                DWORD was;
                if (VirtualProtect(at, sizeof *at, PAGE_READWRITE, &was)) {
                    *at = to;
                    VirtualProtect(at, sizeof *at, was, &was);
                }
            }
}

/* An address as library+offset, and the export before it. */
static void say(FILE *out, void *address)
{
    char    name[MAX_PATH] = "?", *base = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            address, (HMODULE *) &base)) {
        fprintf(out, "    %p\n", address);
        return;
    }
    GetModuleFileNameA((HMODULE) base, name, sizeof name);
    DWORD  offset = (DWORD) ((char *) address - base), best = 0;
    char  *nearest = NULL, *last = strrchr(name, '\\');
    IMAGE_NT_HEADERS     *nt  = (void *) (base + ((IMAGE_DOS_HEADER *) base)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (dir->Size) {
        IMAGE_EXPORT_DIRECTORY *e = (void *) (base + dir->VirtualAddress);
        DWORD *functions = (void *) (base + e->AddressOfFunctions);
        DWORD *names     = (void *) (base + e->AddressOfNames);
        WORD  *ordinals  = (void *) (base + e->AddressOfNameOrdinals);
        for (DWORD i = 0; i < e->NumberOfNames; i++) {
            DWORD at = functions[ordinals[i]];
            if (at <= offset && at >= best) {
                best    = at;
                nearest = base + names[i];
            }
        }
    }
    fprintf(out, "    %s+0x%lx", last ? last + 1 : name, (unsigned long) offset);
    if (nearest)
        fprintf(out, "  %s+0x%lx", nearest, (unsigned long) (offset - best));
    fputc('\n', out);
}

static void whose(FILE *out, const char *what, char *address)
{
    LONG64 now = turns;
    for (LONG64 turn = now; turn > 0 && turn > now - RING; turn--) {
        Freed *f = &ring[turn & (RING - 1)];
        if (f->turn != turn || address < f->block || address >= f->block + (f->size ? f->size : 1))
            continue;
        fprintf(out, "%s %p: byte %llu of a block of %llu freed %lld frees ago by thread %lu\n",
                what, address, (unsigned long long) (address - f->block),
                (unsigned long long) f->size, (long long) (now - turn), f->thread);
        for (int i = 0; i < FRAMES && f->stack[i]; i++)
            say(out, f->stack[i]);
        return;
    }
    fprintf(out, "%s %p: in no block freed lately\n", what, address);
}

static LONG CALLBACK fault(EXCEPTION_POINTERS *at)
{
    EXCEPTION_RECORD *r = at->ExceptionRecord;
    if ((r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION &&
         r->ExceptionCode != EXCEPTION_BREAKPOINT &&
         r->ExceptionCode != 0xC0000374) ||
        IsDebuggerPresent() || InterlockedIncrement(&reports) > 3)
        return EXCEPTION_CONTINUE_SEARCH;

    FILE *out = fopen(path, "a");
    if (!out)
        return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT c = *at->ContextRecord;
    fprintf(out, "-- the fault: %lx in thread %lu, after %lld frees --\n",
            (unsigned long) r->ExceptionCode, GetCurrentThreadId(), (long long) turns);
    if (r->NumberParameters > 1)
        whose(out, "address", (char *) r->ExceptionInformation[1]);
    struct { const char *name; DWORD64 value; } regs[] = {
        { "rdi", c.Rdi }, { "rsi", c.Rsi }, { "rax", c.Rax }, { "rcx", c.Rcx },
        { "rdx", c.Rdx }, { "rbx", c.Rbx }, { "rbp", c.Rbp }, { "r8",  c.R8  },
        { "r9",  c.R9  }, { "r10", c.R10 }, { "r11", c.R11 }, { "r12", c.R12 },
        { "r13", c.R13 }, { "r14", c.R14 }, { "r15", c.R15 },
    };
    for (size_t i = 0; i < sizeof regs / sizeof *regs; i++)
        whose(out, regs[i].name, (char *) regs[i].value);

    fprintf(out, "-- where --\n");
    for (int i = 0; i < 40 && c.Rip; i++) {
        DWORD64 base, frame;
        void   *data;
        say(out, (void *) c.Rip);
        fflush(out);
        RUNTIME_FUNCTION *f = RtlLookupFunctionEntry(c.Rip, &base, NULL);
        if (f) {
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &data, &frame, NULL);
        } else {
            c.Rip = *(DWORD64 *) c.Rsp;
            c.Rsp += 8;
        }
    }
    fclose(out);
    return EXCEPTION_CONTINUE_SEARCH;
}

__declspec(dllexport) void g_io_module_load(void *module)
{
    HMODULE crt = GetModuleHandleA("ucrtbase.dll"), self;
    (void) module;
    if (ring || !crt || !GetEnvironmentVariableA("BTA_FREELOG", path, sizeof path))
        return;
    hold         = GetEnvironmentVariableA("BTA_FREELOG_HOLD", NULL, 0) > 0;
    real_free    = (void *) GetProcAddress(crt, "free");
    real_realloc = (void *) GetProcAddress(crt, "realloc");
    real_size    = (void *) GetProcAddress(crt, "_msize");
    ring         = VirtualAlloc(NULL, sizeof(Freed) * RING, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!ring)
        return;
    /* GIO lets go of a module that brought no extension. */
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       (char *) (void *) g_io_module_load, &self);
    AddVectoredExceptionHandler(1, fault);

    MODULEENTRY32 m = { .dwSize = sizeof m };
    HANDLE        all = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    int           count = 0;
    for (BOOL more = Module32First(all, &m); more; more = Module32Next(all, &m)) {
        if ((HMODULE) m.modBaseAddr == self || (HMODULE) m.modBaseAddr == crt)
            continue;
        divert((char *) m.modBaseAddr, (void *) real_free, (void *) our_free);
        divert((char *) m.modBaseAddr, (void *) real_realloc, (void *) our_realloc);
        count++;
    }
    CloseHandle(all);
    fprintf(stderr, "freelog: on, %d libraries\n", count);
    fflush(stderr);
}

__declspec(dllexport) void g_io_module_unload(void *module) { (void) module; }
