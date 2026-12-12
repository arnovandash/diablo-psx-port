/* port/shim/tasker_fiber.c -- see tasker_fiber.h. Build with emcc and link with -sASYNCIFY. */
#ifndef __EMSCRIPTEN__
#error "tasker_fiber.c needs Emscripten fibers (emscripten/fiber.h)"
#endif
#include <emscripten/fiber.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "tasker_fiber.h"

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
