/* port/shim/tasker_fiber.c -- see tasker_fiber.h.
 * Emscripten uses Asyncify fibers (emscripten/fiber.h); NDS uses ARM9 cooperative context switch (tasker_arm9.S). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "tasker_fiber.h"

#if defined(__EMSCRIPTEN__)
#include <emscripten/fiber.h>

typedef struct TskFiber {
    emscripten_fiber_t fiber;
    TSKF_ENTRY entry;
    void *asyncify_buf;
} TskFiber;

/* TskEnv[0] holds the fiber record pointer (memcpy keeps strict aliasing happy; ILP32 so it fits an int) */
static TskFiber *fib_get(TASK *T) { TskFiber *f; memcpy(&f, &T->TskEnv[0], sizeof f); return f; }
static void fib_set(TASK *T, TskFiber *f) { memcpy(&T->TskEnv[0], &f, sizeof f); }
#define FIB(T) fib_get(T)

static emscripten_fiber_t sched_fiber;
static unsigned char sched_asyncify[TSK_PORT_ASYNCIFY_STACK_BYTES] __attribute__((aligned(16)));
static int sched_ready;
static int restart_pending;

static void trampoline(void *arg)
{
    TASK *T = (TASK *)arg;
    FIB(T)->entry(T);
    abort();   /* entry() must switch away and never return (ExecuteTask does) */
}

void TSKF_Init(TASK *T)
{
    fib_set(T, 0);
}

void TSKF_Start(TASK *T, TSKF_ENTRY entry)
{
    TskFiber *f = FIB(T);
    uintptr_t base, top;

    if (!f) {
        f = (TskFiber *)calloc(1, sizeof(TskFiber));
        f->asyncify_buf = malloc(TSK_PORT_ASYNCIFY_STACK_BYTES);
        fib_set(T, f);
    }
    f->entry = entry;
    /* The game's stack-flood mark lives in the first word of T->Stack, and -sSTACK_OVERFLOW_CHECK writes its own
     * cookie at the fiber's stack limit: keep the C stack 16 bytes above the mark so they do not collide. */
    base = ((uintptr_t)T->Stack + 16u + 15u) & ~(uintptr_t)15u;
    top = ((uintptr_t)T->Stack + T->StackSize) & ~(uintptr_t)15u;
    emscripten_fiber_init(&f->fiber, trampoline, T, (void *)base, (size_t)(top - base),
                          f->asyncify_buf, TSK_PORT_ASYNCIFY_STACK_BYTES);
}

void TSKF_Run(TASK *T)
{
    if (!sched_ready) {
        emscripten_fiber_init_from_current_context(&sched_fiber, sched_asyncify, sizeof sched_asyncify);
        sched_ready = 1;
    }
    for (;;) {
        emscripten_fiber_swap(&sched_fiber, &FIB(T)->fiber);
        if (!restart_pending)
            break;
        restart_pending = 0;
        TSKF_Start(T, FIB(T)->entry);   /* same entry (ExecuteTask), Main was already repointed */
    }
}

void TSKF_Yield(TASK *T)
{
    emscripten_fiber_swap(&FIB(T)->fiber, &sched_fiber);
}

void TSKF_YieldRestart(TASK *T)
{
    restart_pending = 1;
    emscripten_fiber_swap(&FIB(T)->fiber, &sched_fiber);
    abort();    /* the restarted fiber has a fresh stack; this one is abandoned */
}

void TSKF_Free(TASK *T)
{
    TskFiber *f = FIB(T);
    if (f) {
        free(f->asyncify_buf);
        free(f);
        fib_set(T, 0);
    }
}

#elif defined(__NDS__)

extern void arm9_ctx_swap(uint32_t *from, uint32_t *to);
extern void arm9_fiber_trampoline(void);

static uint32_t sched_ctx[10];
static int restart_pending;

void TSKF_Init(TASK *T)
{
    memset(T->TskEnv, 0, sizeof T->TskEnv);
}

void TSKF_Start(TASK *T, TSKF_ENTRY entry)
{
    uintptr_t top = ((uintptr_t)T->Stack + T->StackSize) & ~(uintptr_t)7u;
    uint32_t *ctx = (uint32_t *)T->TskEnv;

    /* Painted so that the real stack use can be read back; the first word is the game's own end mark. */
    { uint32_t *q = (uint32_t *)T->Stack + 1; while (q < (uint32_t *)top) *q++ = 0x5a5a5a5au; }
    memset(ctx, 0, 12 * sizeof(uint32_t));
    ctx[0] = (uint32_t)(uintptr_t)T;                       /* r4 = T */
    ctx[1] = (uint32_t)(uintptr_t)entry;                   /* r5 = entry */
    ctx[8] = (uint32_t)top;                                /* sp */
    ctx[9] = (uint32_t)(uintptr_t)arm9_fiber_trampoline;   /* lr */
    ctx[10] = (uint32_t)(uintptr_t)entry;                  /* saved entry for YieldRestart */
}

void TSKF_Run(TASK *T)
{
    uint32_t *ctx = (uint32_t *)T->TskEnv;
    for (;;) {
        arm9_ctx_swap(sched_ctx, ctx);
        if (!restart_pending)
            break;
        restart_pending = 0;
        TSKF_Start(T, (TSKF_ENTRY)(uintptr_t)ctx[10]);
    }
}

void TSKF_Yield(TASK *T)
{
    arm9_ctx_swap((uint32_t *)T->TskEnv, sched_ctx);
}

void TSKF_YieldRestart(TASK *T)
{
    restart_pending = 1;
    arm9_ctx_swap((uint32_t *)T->TskEnv, sched_ctx);
    for (;;) {}
}

void TSKF_Free(TASK *T)
{
    memset(T->TskEnv, 0, sizeof T->TskEnv);
}

#else
#error "tasker_fiber.c requires __EMSCRIPTEN__ or __NDS__"
#endif
