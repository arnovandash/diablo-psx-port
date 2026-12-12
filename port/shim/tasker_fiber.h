/* port/shim/tasker_fiber.h -- Emscripten fiber backend for recon/glibdev/source/tasker.c (DIABLO_PORT).
 *
 * The PSX TASKER ran each task on its own GAL-allocated stack and switched with a hand-edited
 * setjmp/longjmp pair.  In the browser that cannot work, so every task becomes an Emscripten fiber
 * (emscripten/fiber.h; needs -sASYNCIFY).  The public TSK_* API is unchanged.
 *
 *   task fiber C stack      = the task's GAL stack block (TASK.Stack / TASK.StackSize), exactly where the
 *                             original ran, so TSK_IsStackCorrupted()'s end-mark checks keep meaning
 *   task fiber Asyncify buf = a small malloc'ed buffer (TSK_PORT_ASYNCIFY_STACK_BYTES, default 16 KB)
 *   scheduler context       = the caller of TSK_DoTasks (emscripten_fiber_init_from_current_context)
 *
 * The per-task fiber record hangs off TASK.TskEnv[0] (the 48 byte jmp_buf slot is unused on the port),
 * so struct TASK keeps its size and layout.
 */
#ifndef PORT_TASKER_FIBER_H
#define PORT_TASKER_FIBER_H

#include "glibdev/tasker.h"

#ifndef TSK_PORT_ASYNCIFY_STACK_BYTES
#define TSK_PORT_ASYNCIFY_STACK_BYTES (16 * 1024)
#endif
/* GAL block size multiplier for task stacks: wasm frames are not MIPS frames and stack depth is
 * hard to predict, so the port allocates more. Override with -DTSK_PORT_STACK_SCALE=n. */
#ifndef TSK_PORT_STACK_SCALE
#define TSK_PORT_STACK_SCALE 4
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*TSKF_ENTRY)(TASK *T);

/* Clear the fiber slot of a freshly allocated TASK (GAL memory is not zeroed). */
void TSKF_Init(TASK *T);
/* (Re)initialise T's fiber so that the next TSKF_Run starts entry(T) on a fresh stack. */
void TSKF_Start(TASK *T, TSKF_ENTRY entry);
/* Scheduler -> task. Returns when the task yields (TSKF_Yield), dies, or restarts (handled inside). */
void TSKF_Run(TASK *T);
/* Task -> scheduler. Returns when the scheduler resumes the task. */
void TSKF_Yield(TASK *T);
/* Task -> scheduler requesting that the scheduler restart the task from entry() immediately (the port of
 * TSK_JumpAndResetStack). Does not return. */
void TSKF_YieldRestart(TASK *T);
/* Release the fiber record (call before the TASK block is freed). */
void TSKF_Free(TASK *T);

#ifdef __cplusplus
}
#endif
#endif
