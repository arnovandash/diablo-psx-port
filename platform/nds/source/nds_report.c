/* platform/nds/source/nds_report.c -- crash, error and hang reports.
 *
 * Every report goes to the lower screen and to fat:/diablo/boot.log, flushed before the console stops. It names what
 * the game was doing (level, class, seed, load stage, memory) and a backtrace: return addresses found on the stack,
 * each checked to follow a call instruction. Symbolise with tools/nds_symbols.py against the ELF of the same build.
 * The build has no frame pointers, so an address left over from an earlier call can appear in the list. */
#include <nds.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

extern void nds_boot_log(const char *s);
extern void nds_log_flush(void);
extern void nds_touch_show_console(void);
extern unsigned int nds_platform_ms(void);
extern volatile int nds_where;
extern void port_state_get(int *v);              /* recon/source/diablo.cpp */
extern unsigned long GAL_GetFreeMem(unsigned long type);
extern unsigned long GAL_LargestFreeBlock(unsigned long type);
extern char __text_start[], __text_end[];
extern uint32_t __sp_irq[];

/* Only the ITCM that exists: most of 0x01000000-0x02000000 faults on read, and any stack word can
 * look like an address there. */
extern char __itcm_start[], __itcm_end[];
#define ITCM_LO ((uint32_t)(uintptr_t)__itcm_start)
#define ITCM_HI ((uint32_t)(uintptr_t)__itcm_end)

/* Progress: load stages and drawn frames. The watchdog fires when neither moves, or a level load never ends. */
#define STALL_MS 60000u
#define LOAD_MS  240000u
#define HUNG_LOAD_MS 60000                        /* no interrupt poll, during a level load */
volatile uint32_t nds_progress;
static uint32_t wd_seen, wd_since;
static volatile uint32_t load_since;             /* 0 = not loading */
static const char *volatile stage = "boot";
static volatile int wd_fired;

static void report_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void report_line(const char *fmt, ...)
{
    static char b[240];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    printf("%s\n", b);
    nds_boot_log(b);
}

void nds_report_state(const char *tag)
{
    int v[14];
    struct mallinfo mi = mallinfo();
    port_state_get(v);
    report_line("%s class=%d lvl=%d set=%d/%d type=%d pos=%d,%d mode=%d hp=%d seed=%u ms=%u",
                tag, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], (unsigned)v[9], nds_platform_ms());
    report_line("%s stage=%s galfree=%lu galbig=%lu heapfree=%lu where=%d", tag, stage,
                GAL_GetFreeMem(0x1), GAL_LargestFreeBlock(0x1),
                (unsigned long)((char *)getHeapLimit() - (char *)sbrk(0)) + (unsigned long)mi.fordblks, nds_where);
}

static int is_return_address(uint32_t v)
{
    uint32_t a = v & ~1u;
    int in_text = a >= (uint32_t)(uintptr_t)__text_start + 4 && a < (uint32_t)(uintptr_t)__text_end;
    if (!in_text && !(a >= ITCM_LO + 4 && a < ITCM_HI)) return 0;
    if (v & 1) {                                 /* Thumb: BL/BLX pair, or BLX Rm */
        uint16_t h1 = *(const uint16_t *)(uintptr_t)(a - 4), h2 = *(const uint16_t *)(uintptr_t)(a - 2);
        return ((h1 & 0xf800) == 0xf000 && (h2 & 0xe800) == 0xe800) || (h2 & 0xff87) == 0x4780;
    }
    if (a & 3) return 0;
    {
        uint32_t w = *(const uint32_t *)(uintptr_t)(a - 4);
        return (w & 0x0f000000) == 0x0b000000 || (w & 0x0ffffff0) == 0x012fff30 || (w & 0xfe000000) == 0xfa000000;
    }
}

static void report_backtrace(uint32_t sp)
{
    static char b[240];
    const uint32_t *p = (const uint32_t *)(uintptr_t)(sp & ~3u);
    int i, n = 0, len = snprintf(b, sizeof b, "[bt]");
    int in_ram = (sp >= 0x02000000u && sp < 0x02400000u) || (sp >= 0x02ff0000u && sp < 0x03000000u) ||
                 (sp >= (uint32_t)(uintptr_t)__sp_irq - 0x4000u && sp < (uint32_t)(uintptr_t)__sp_irq + 0x1000u);
    for (i = 0; in_ram && i < 1024 && n < 24; i++) {
        uint32_t at = (uint32_t)(uintptr_t)(p + i);
        if (at == 0x02400000u || at == 0x02ff8000u || at == 0x03000000u) break;   /* end of RAM or DTCM */
        if (!is_return_address(p[i])) continue;
        len += snprintf(b + len, sizeof b - (size_t)len, " %08lx", (unsigned long)p[i]);
        if (++n % 12 == 0) {
            printf("%s\n", b);
            nds_boot_log(b);
            len = snprintf(b, sizeof b, "[bt]");
        }
    }
    if (n % 12) {
        printf("%s\n", b);
        nds_boot_log(b);
    }
}

/* A fatal error reported by the game (DBG_Error, eacexit, abort): state and the caller chain, then the card. */
__attribute__((noinline)) void nds_report_fatal(const char *what)
{
    volatile uint32_t here = 0;
    nds_touch_show_console();
    report_line("[fatal] %s", what);
    nds_report_state("[fatal]");
    report_backtrace((uint32_t)(uintptr_t)&here);
    wd_fired = 1;                                /* stopped on purpose: the watchdog stays quiet */
    nds_log_flush();
}

void abort(void)
{
    nds_report_fatal("abort()");
    for (;;) swiWaitForVBlank();
}

static void crash_handler(void)
{
    const uint32_t *r = (const uint32_t *)exceptionRegisters;
    static int again;
    wd_fired = 1;
    if (again++) for (;;) { }                    /* a fault while reporting */
    nds_touch_show_console();
    report_line("[crash] pc=%08lx lr=%08lx sp=%08lx cpsr=%08lx", (unsigned long)r[15], (unsigned long)r[14],
                (unsigned long)r[13], (unsigned long)r[16]);
    report_line("[crash] r0=%08lx r1=%08lx r2=%08lx r3=%08lx r4=%08lx r5=%08lx r6=%08lx r7=%08lx",
                (unsigned long)r[0], (unsigned long)r[1], (unsigned long)r[2], (unsigned long)r[3],
                (unsigned long)r[4], (unsigned long)r[5], (unsigned long)r[6], (unsigned long)r[7]);
    nds_report_state("[crash]");
    report_backtrace(r[13]);
    nds_log_flush();
    for (;;) { }
}

/* BOUNDS=1 build: -fsanitize=bounds-strict calls this; name each bad site once and carry on. */
struct ubsan_loc { const char *file; uint32_t line, column; };
struct ubsan_oob { struct ubsan_loc loc; const void *array_type, *index_type; };
void __ubsan_handle_out_of_bounds(struct ubsan_oob *d, uintptr_t index)
{
    static const struct ubsan_oob *seen[192];
    static int n;
    int i;
    for (i = 0; i < n; i++) if (seen[i] == d) return;
    if (n == 192) return;
    seen[n++] = d;
    report_line("[bounds] %s:%u:%u index %d pc=%08lx", d->loc.file, (unsigned)d->loc.line, (unsigned)d->loc.column,
                (int)index, (unsigned long)((uint32_t)(uintptr_t)__builtin_return_address(0) & ~1u));
    { volatile uint32_t here = 0; report_backtrace((uint32_t)(uintptr_t)&here); }
    nds_log_flush();
}

void nds_report_init(void)
{
    defaultExceptionHandler();
    setExceptionHandler(crash_handler);
}

/* ---------------------------------------------------------------------------------- load stages and the watchdog */
void nds_load_stage(const char *name)
{
    int first = !load_since;
    stage = name;
    nds_progress++;
    if (first) { load_since = nds_platform_ms(); if (!load_since) load_since = 1; }   /* 0 = no load */
    report_line("[load] %s ms=%u", name, nds_platform_ms());
    if (first) nds_report_state("[load]");
    nds_log_flush();                             /* a load that never ends is named on the card */
}

void nds_report_int(const char *name, int v) { report_line("[info] %s %d", name, v); }

/* Bytes of the running task's stack that were never written (tasks' stacks are painted when they start). */
static void report_stack_headroom(void)
{
    extern unsigned int *port_stackmarks[16];
    extern int port_nstackmarks;
    uint32_t here = (uint32_t)(uintptr_t)__builtin_frame_address(0);
    unsigned int *base = 0, *q;
    int i;
    for (i = 0; i < port_nstackmarks; i++) {
        unsigned int *m = port_stackmarks[i];
        if (m && (uint32_t)(uintptr_t)m < here && (!base || m > base)) base = m;
    }
    if (!base || here - (uint32_t)(uintptr_t)base > 0x20000u) return;
    for (q = base + 1; q < (unsigned int *)(uintptr_t)here && *q == 0x5a5a5a5au; q++) { }
    report_line("[info] task stack never used: %d bytes (mark %s)", (int)((q - base - 1) * 4),
                q == base + 1 ? "REACHED" : "clear");
}

void nds_load_done(void)
{
    report_stack_headroom();
    nds_load_stage("done");
    load_since = 0;
    nds_report_state("[level]");
    nds_log_flush();
}

/* After a sleep or a long blocking job: start the watchdog's clocks again. */
void nds_watchdog_reset(void)
{
    wd_since = nds_platform_ms();
    if (load_since) load_since = wd_since ? wd_since : 1;
}

static uint32_t wd_pc;
static int wd_kind;

/* Runs in place of the interrupted code, on its stack: it never returns, the game is stuck anyway. */
static __attribute__((target("arm"), noinline)) void watchdog_report(void)
{
    static const char *const kind[] = { "no interrupt poll (hang)", "no frame or load progress", "level load too long" };
    uint32_t sp;
    __asm__ volatile("mov %0, sp" : "=r"(sp));
    nds_touch_show_console();
    report_line("[watchdog] %s pc=%08lx", kind[wd_kind], (unsigned long)wd_pc);
    nds_report_state("[watchdog]");
    report_backtrace(sp);
    nds_log_flush();
    for (;;) swiWaitForVBlank();
}

/* From the 1 ms timer interrupt. hung: the game has not polled its interrupts for 10 s. */
void nds_watchdog_tick(uint32_t now, int hung)
{
    uint32_t p = nds_progress;
    int kind, card;
    if (p != wd_seen) { wd_seen = p; wd_since = now; }
    if (wd_fired) return;
    /* A level generator may run for many seconds without polling (14 s measured): not a hang. */
    if (hung && load_since && now - load_since < HUNG_LOAD_MS) hung = 0;
    if (hung) kind = 0;
    else if (now - wd_since > STALL_MS) kind = 1;
    else if (load_since && now - load_since > LOAD_MS) kind = 2;
    else return;
    /* The BIOS pushed {r0-r3, r12, lr_irq} on the IRQ stack, then libnds's IntrMain {irq mask, spsr, lr}. */
    wd_pc = __sp_irq[-1] - 4;
    wd_kind = kind;
    /* In the middle of card work the report would damage the card: try again at a later tick. */
    card = nds_where == 1 || nds_where == 2 || nds_where == 5;
    if (card && now - wd_since < 2 * STALL_MS) return;
    wd_fired = 1;
    /* No printf here: from the interrupt it faults (seen on the bench). watchdog_report prints. */
    if (card || ((__sp_irq[-8] & 0x1f) != 0x1f && (__sp_irq[-8] & 0x1f) != 0x10)) {
        nds_touch_show_console();                 /* screen only: whatever is already on it */
        return;
    }
    __sp_irq[-1] = ((uint32_t)(uintptr_t)watchdog_report & ~3u) + 4;
    __sp_irq[-8] &= ~0x20u;                      /* return in ARM state */
}
