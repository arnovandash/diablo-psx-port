/* Host test for the fiber TASKER (recon/glibdev/source/tasker.c under DIABLO_PORT).
 * Build + run: port/shim/tests/run_tests.sh  (needs emcc and node).  Exercises: task start, TSK_Sleep with
 * deep/indirect call chains, TSK_Die, fall-off-the-end death, TSK_JumpAndResetStack (restart in the same
 * slice), TSK_Kill of another task, TSK_KillTasks, adding a task from a running task, stack end marks. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "glibdev/tasker.h"
#include "port/shim/hw.h"

typedef struct MEM_INIT_INFO {
    void *Mem; unsigned long Size, Type; char *TypeString; unsigned short Alignment;
    void (*MemMove)(void *, void *, unsigned long);
    struct MEM_INIT_INFO *NextInitBlock; unsigned short Flags; void *Empty, *Used;
} MEM_INIT_INFO;
extern void GAL_InitModule(void);
extern unsigned char GAL_AddMemType(MEM_INIT_INFO *);
extern int GSYS_InitMachine(void);

int ResetCallback(void) { return 0; }                  /* Sony stub */
unsigned int GSYS_MemStart, GSYS_MemEnd;               /* normally psxsrc/mem.cpp */

static char trace[4096];
static void T(const char *s) { strcat(trace, s); }
static void Tn(const char *s, int n) { char b[32]; sprintf(b, "%s%d ", s, n); strcat(trace, b); }

static int check_fail;
#define CHECK(c) do { if (!(c)) { printf("CHECK FAILED line %d: %s\n", __LINE__, #c); check_fail = 1; } } while (0)

/* deep + indirect: sleeps from inside nested calls reached through a function pointer */
static void sleepy(int depth, int *acc)
{
    volatile char pad[200];
    pad[0] = (char)depth;
    if (depth == 0) {
        TSK_Sleep(1);
        *acc += pad[0] + 1;
        return;
    }
    {
        void (*fp)(int, int *) = (void (*)(int, int *))sleepy;
        fp(depth - 1, acc);
    }
    *acc += pad[0];
}

static void taskA(TASK *t)
{
    int i, acc = 0;
    (void)t;
    for (i = 0; i < 5; i++) {
        Tn("A", i);
        sleepy(10, &acc);
        CHECK(!TSK_IsStackCorrupted(TSK_GetCurrentTask()));
    }
    CHECK(acc == 5 * (1 + 10 * 11 / 2));
    T("Aend ");
    /* returns: ExecuteTask kills it */
}

static void taskB(TASK *t)
{
    int i;
    (void)t;
    for (i = 0; i < 3; i++) {
        Tn("B", i);
        TSK_Sleep(2);
    }
    T("Bdie ");
    TSK_Die();
    T("BUNREACHABLE ");
}

static void taskC2(TASK *t)
{
    (void)t;
    T("C2 ");
    TSK_Sleep(1);
    T("C2b ");
}

static void taskC(TASK *t)
{
    (void)t;
    T("C1 ");
    TSK_Sleep(1);
    T("C1b ");
    TSK_JumpAndResetStack(taskC2);
    T("CUNREACHABLE ");
}

static void spawned(TASK *t) { (void)t; T("S "); TSK_Sleep(3); T("Send "); }

static void taskD(TASK *t)
{
    (void)t;
    TSK_Sleep(2);
    T("Dspawn ");
    CHECK(TSK_AddTask(0x40, spawned, 0x1000, 0) != NULL);
    TSK_Sleep(1);
    T("Dkillothers ");
    CHECK(TSK_KillTasks(TSK_GetCurrentTask(), 0x10, 0xF0) >= 1);   /* kills class 0x10 tasks (E) */
    TSK_Sleep(1);
}

/* setjmp/longjmp as the game uses it (CreateLevel, PlayFMVOverLay): the jmp_buf is the PSX int[12] and the
 * functions are declared by the game itself. Also exercised across a TSK_Sleep inside a task. */
static jmp_buf sj_env;
static void sj_far(int sleepfirst)
{
    if (sleepfirst) TSK_Sleep(1);
    T("longjmp ");
    longjmp(sj_env, 7);
}
static int sj_result;
static void taskF(TASK *t)
{
    (void)t;
    if (!(sj_result = setjmp(sj_env)))
        sj_far(1);
    Tn("F", sj_result);
}

static int e_runs;
static void taskE(TASK *t)
{
    (void)t;
    for (;;) { e_runs++; TSK_Sleep(1); }
}

int main(void)
{
    static MEM_INIT_INFO mem;
    int frame, alive;
    TASK *tk;

    GSYS_InitMachine();
    GAL_InitModule();
    mem.Mem = port_work_ram; mem.Size = 256 * 1024; mem.Type = 1; mem.TypeString = "Work Ram"; mem.Alignment = 4;
    CHECK(GAL_AddMemType(&mem));
    CHECK(TSK_OpenModule(1));

    CHECK(TSK_AddTask(0x01, taskA, 0x800, 0));
    CHECK(TSK_AddTask(0x02, taskB, 0x800, 0));
    CHECK(TSK_AddTask(0x03, taskC, 0x800, 0));
    CHECK(TSK_AddTask(0x04, taskD, 0x800, 0));
    CHECK(TSK_AddTask(0x10, taskE, 0x800, 0));
    CHECK(TSK_AddTask(0x05, taskF, 0x2000, 0));
    {   /* same without a task: scheduler context */
        if (!(sj_result = setjmp(sj_env))) sj_far(0);
        CHECK(sj_result == 7);
    }
    TSK_SetExtraStackProtection(0);

    for (frame = 0; frame < 20; frame++) {
        char b[16]; sprintf(b, "|f%d ", frame); T(b);
        TSK_DoTasks();
    }
    alive = 0;
    for (tk = TSK_GetFirstActive(); tk; tk = tk->Next)
        alive++;
    printf("%s\n", trace);
    printf("alive=%d e_runs=%d\n", alive, e_runs);
    CHECK(strstr(trace, "Aend ") != NULL);
    CHECK(strstr(trace, "Bdie ") != NULL && strstr(trace, "BUNREACHABLE") == NULL);
    CHECK(strstr(trace, "C1b C2 ") != NULL);          /* restart happens inside the same slice */
    CHECK(strstr(trace, "CUNREACHABLE") == NULL);
    CHECK(strstr(trace, "Dspawn ") && strstr(trace, "S ") && strstr(trace, "Send "));
    CHECK(strstr(trace, "longjmp F7 "));
    CHECK(alive == 0);
    CHECK(e_runs > 0 && e_runs < 20);                 /* killed by D mid-run */
    printf(check_fail ? "TASKER TEST FAILED\n" : "TASKER TEST PASSED\n");
    return check_fail;
}
