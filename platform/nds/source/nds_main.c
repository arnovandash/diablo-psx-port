/* platform/nds/source/nds_main.c -- Nintendo DS entry point, hardware timers, DLDI/FAT,
 * Slot-2 probe, and bottom-screen debug console.
 *
 * Kept strictly separate from PsyQ headers (<libgpu.h>, etc.) so libnds types do not
 * collide with PsyQ types.
 */
#include <nds.h>
#include <nds/arm9/dldi.h>
#include <nds/arm9/peripherals/slot2.h>
#include <fat.h>
#include <stdio.h>
#include <sys/stat.h>

extern void GLIB_Main(void);
extern int CdInit(void);
extern void hostfs_init(void);
extern void port_settings_load(void);
extern void nds_gpu_init(void);

extern unsigned char port_work_ram[];
extern const unsigned long port_work_ram_size;
extern int port_nds_font;

int port_play_fmv = 1;   /* nds_fmv.c */

static volatile uint32_t g_ms_ticks = 0;
static volatile uint32_t g_vblanks = 0;

extern void nds_gpu_vblank(void);
extern void nds_spu_tick(void);
extern int  nds_gpu_busy(void);
void nds_boot_log(const char *s);
void nds_log_flush(void);

/* What the main thread is doing in places that can block: 1 SD read, 2 SD write, 3 waiting for the 3D upload,
 * 4 entering sleep, 5 restarting the SD card. Shown by the hang detector. */
volatile int nds_where = 0;
static volatile uint32_t g_alive_ms = 0;   /* last time the game polled its interrupts */
void nds_alive(void) { g_alive_ms = g_ms_ticks; }

/* Hang detector: no poll for HANG_MS means the game is stuck. Says where on the lower screen. */
#define HANG_MS 10000
extern uint32_t __sp_irq[];
static void hang_report(void)
{
    { extern void nds_touch_show_console(void); nds_touch_show_console(); }
    /* the dispatcher pushed {irq bit, spsr, lr_irq} first: lr_irq - 4 is the interrupted instruction */
    printf("\n[hang] pc=%08lx where=%d gx=%d\nms=%lu vb=%lu\n", (unsigned long)(__sp_irq[-1] - 4), nds_where,
           nds_gpu_busy(), (unsigned long)g_ms_ticks, (unsigned long)g_vblanks);
}

/* The game's tasks have stacks of 2 to 4 KB, and any of them can end up polling interrupts, reading the card or
 * writing the log; the card driver of a real flashcard needs more than the emulator's. That work runs here, as PS1
 * interrupts ran on their own stack. fn must not switch tasks. */
#define IO_STACK_BYTES 12288
static uint32_t io_stack[IO_STACK_BYTES / 4] __attribute__((aligned(8)));
extern void arm9_call_on_stack(void (*fn)(void *), void *arg, void *top);
void nds_call_io(void (*fn)(void *), void *arg)
{
    uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    if (sp > (uintptr_t)io_stack && sp <= (uintptr_t)io_stack + sizeof io_stack) { fn(arg); return; }
    arm9_call_on_stack(fn, arg, (uint8_t *)io_stack + sizeof io_stack);
}

#ifndef NDS_PROF_SAMPLES
#define NDS_PROF_SAMPLES 0
#endif
#if NDS_PROF_SAMPLES
/* Sampling profiler (bench only): the interrupted instruction of every 1 ms tick. tools/nds_profile.py reads the
 * ring over the IPC socket and maps it to functions. */
volatile uint32_t nds_prof_pc[NDS_PROF_SAMPLES];
volatile uint32_t nds_prof_n;
#endif

static void ms_timer_isr(void)
{
#if NDS_PROF_SAMPLES
    nds_prof_pc[nds_prof_n++ % NDS_PROF_SAMPLES] = __sp_irq[-1] - 4;
#endif
    static int reported;
    /* Count elapsed time, not interrupts: ticks are lost while the card driver keeps interrupts off. */
    static uint16_t last;
    static uint32_t acc;
    uint16_t now = TIMER_DATA(1);
    acc += (uint32_t)(uint16_t)(now - last) * 1000u;
    last = now;
    while (acc >= 523656u) { acc -= 523656u; g_ms_ticks++; }
    if (g_alive_ms && g_ms_ticks - g_alive_ms > HANG_MS) {
        if (!reported) { reported = 1; hang_report(); }
    } else {
        reported = 0;
    }
    nds_spu_tick();
}

static void vblank_isr(void)
{
    g_vblanks++;
    nds_gpu_vblank();
}

unsigned int nds_platform_ms(void)
{
    return (unsigned int)g_ms_ticks;
}

unsigned int nds_platform_vblanks(void)
{
    return (unsigned int)g_vblanks;
}

void nds_platform_wait_vblank(void)
{
    swiWaitForVBlank();
}

void nds_platform_halt(void)
{
    while (1) {
        swiWaitForVBlank();
    }
}

unsigned int nds_platform_keys_held(void)
{
    scanKeys();
    return (unsigned int)keysHeld();
}

unsigned short nds_platform_pad_bits(void)
{
    uint32_t k;
    unsigned short p = 0;
    scanKeys();
    k = keysHeld();
    if (k & KEY_UP)     p |= (1 << 12); /* PADLup */
    if (k & KEY_RIGHT)  p |= (1 << 13); /* PADLright */
    if (k & KEY_DOWN)   p |= (1 << 14); /* PADLdown */
    if (k & KEY_LEFT)   p |= (1 << 15); /* PADLleft */
    if (k & KEY_X)      p |= (1 << 4);  /* PADRup (Triangle) */
    if (k & KEY_A)      p |= (1 << 5);  /* PADRright (Circle) */
    if (k & KEY_B)      p |= (1 << 6);  /* PADRdown (Cross) */
    if (k & KEY_Y)      p |= (1 << 7);  /* PADRleft (Square) */
    if (k & KEY_L)      p |= (1 << 2);  /* PADL1 */
    if (k & KEY_R)      p |= (1 << 3);  /* PADR1 */
    if (k & KEY_SELECT) p |= (1 << 8);  /* PADselect */
    if (k & KEY_START)  p |= (1 << 11); /* PADstart */
    /* L2/R2 and the combo actions come from the touch panel (nds_touch.c) */
    {
        extern uint16_t nds_touch_pad(uint32_t keys);
        p |= nds_touch_pad(k);
    }
    return p;
}

static int g_boot_log_ready = 0;

/* Log lines collect in RAM and go to the card in one write: opening, appending and closing a file costs tens of
 * milliseconds on a real card. Written when the buffer fills, every LOG_FLUSH_MS, before sleep and on a crash. */
#define LOG_BYTES    2048
#define LOG_FLUSH_MS 20000
static char log_buf[LOG_BYTES];
static int  log_len;
static uint32_t log_flushed_ms;

static void log_flush_io(void *arg)
{
    FILE *f;
    (void)arg;
    if (!g_boot_log_ready || !log_len) return;
    nds_where = 2;
    f = fopen("fat:/diablo/boot.log", "a");
    if (f) {
        fwrite(log_buf, 1, (size_t)log_len, f);
        fclose(f);
    }
    nds_where = 0;
    log_len = 0;
    log_flushed_ms = g_ms_ticks;
}
void nds_log_flush(void) { nds_call_io(log_flush_io, NULL); }

void nds_boot_log(const char *s)
{
    int n = (int)strlen(s);
    if (n > LOG_BYTES - 1) n = LOG_BYTES - 1;
    if (log_len + n + 1 > LOG_BYTES) nds_log_flush();
    if (log_len + n + 1 > LOG_BYTES) return;
    memcpy(log_buf + log_len, s, (size_t)n);
    log_len += n;
    log_buf[log_len++] = '\n';
    /* Startup lines go out one by one, so that a crash or hang on the way to the menu is in the log. */
    { static int lines; if (lines < 150) { lines++; nds_log_flush(); } }
}

/* From the game's poll, outside any card access. */
void nds_log_poll(void)
{
    if (log_len && g_ms_ticks - log_flushed_ms > LOG_FLUSH_MS) nds_log_flush();
}

/* Lid closed. libnds would put the console to sleep on its own whenever the game waits for a frame; that is
 * switched off in main() and done here instead, with the card idle and the 3D queue empty. The card and its
 * controller can lose their state during a long sleep, so the card is started again before anything uses it. */
volatile int nds_sleep_test = 0;   /* bench: 1 = run everything except the sleep itself */
void nds_lid_poll(void)
{
    char b[96];
    const DISC_INTERFACE *io;
    int i, ok, test = nds_sleep_test;
    static int seen_open, closed;
    /* until the ARM7 has sent its first input message the lid reads as closed */
    if (!(keysHeld() & KEY_LID)) { seen_open = 1; closed = 0; }
    else if (seen_open) closed++;
    if (closed < 20 && !test) return;
    closed = 0;
    nds_sleep_test = 0;
    nds_boot_log("[sleep] lid closed");
    nds_log_flush();
    nds_where = 4;
    for (i = 0; i < 30 && nds_gpu_busy(); i++) swiWaitForVBlank();
    if (!test) systemSleep();
    for (i = 0; i < 6; i++) swiWaitForVBlank();
    nds_where = 5;
    io = dldiGetInternal();
    ok = io && io->startup();
    nds_where = 4;
    for (i = 0; i < 120; i++) { swiWaitForVBlank(); nds_alive(); scanKeys(); if (!(keysHeld() & KEY_LID)) break; }
    nds_where = 0;
    nds_alive();
    snprintf(b, sizeof b, "[sleep] awake, card restart %s", ok ? "ok" : "FAILED");
    nds_boot_log(b);
    printf("%s\n", b);
    nds_log_flush();
}

static void debug_puts_io(void *arg)
{
    const char *s = arg;
    fputs(s, stderr);
    fputc('\n', stderr);
    fflush(stderr);
    nds_boot_log(s);
}
void nds_debug_puts(const char *s) { nds_call_io(debug_puts_io, (void *)(uintptr_t)s); }

/* Crash logger: registers plus words on the stack that look like code addresses (candidate
 * return addresses), on screen and appended to boot.log, for addr2line against the ELF. */
extern char __text_start[], __text_end[];
static int looks_like_code(uint32_t v)
{
    uint32_t a = v & ~1u;
    return a >= (uint32_t)(uintptr_t)__text_start && a < (uint32_t)(uintptr_t)__text_end;
}

static void crash_handler(void)
{
    static char buf[200];
    const uint32_t *r = (const uint32_t *)exceptionRegisters;
    const uint32_t *sp = (const uint32_t *)(uintptr_t)r[13];
    int i, n = 0, len;
    { extern void nds_touch_show_console(void); nds_touch_show_console(); }
    snprintf(buf, sizeof buf, "[crash] pc=%08lx lr=%08lx sp=%08lx r0=%08lx r1=%08lx r2=%08lx r3=%08lx",
             (unsigned long)r[15], (unsigned long)r[14], (unsigned long)r[13],
             (unsigned long)r[0], (unsigned long)r[1], (unsigned long)r[2], (unsigned long)r[3]);
    printf("%s\n", buf);
    nds_boot_log(buf);
    len = snprintf(buf, sizeof buf, "[crash] stack:");
    if ((uintptr_t)sp >= 0x02000000u && (uintptr_t)sp < 0x03000000u + 0x8000u) {
        for (i = 0; i < 256 && n < 12; i++) {
            if (looks_like_code(sp[i])) {
                len += snprintf(buf + len, sizeof buf - (size_t)len, " %08lx", (unsigned long)sp[i]);
                n++;
            }
        }
    }
    printf("%s\n", buf);
    nds_boot_log(buf);
    nds_log_flush();
    for (;;) { }
}

int main(void)
{
    struct stat st;

    defaultExceptionHandler();
    setExceptionHandler(crash_handler);
    lcdMainOnTop();
    videoSetModeSub(MODE_0_2D);
    vramSetBankH(VRAM_H_SUB_BG);
    consoleInit(NULL, 0, BgType_Text4bpp, BgSize_T_256x256, 15, 0, false, true);
    { extern void nds_touch_init(void); nds_touch_init(); }
    consoleDebugInit(DebugDevice_NOCASH);
    disableSleep();   /* see nds_lid_poll */
    { unsigned i; for (i = 0; i < IO_STACK_BYTES / 4; i++) io_stack[i] = 0x5a5a5a5au; }
    nds_gpu_init();
    TIMER_DATA(1) = 0;
    TIMER_CR(1) = TIMER_ENABLE | TIMER_DIV_64;   /* NDS_TICKS: profiling clock */
    { extern void nds_spu_init(void); nds_spu_init(); }

    timerStart(0, ClockDivider_64, TIMER_FREQ_64(1000), ms_timer_isr);
    irqSet(IRQ_VBLANK, vblank_isr);

    printf("[boot] diablo-psx-port NDS (M1B)\n");
    fprintf(stderr, "[boot] diablo-psx-port NDS (M1B)\n");
    printf("[boot] work ram %p..%p\n",
           (void *)port_work_ram,
           (void *)(port_work_ram + port_work_ram_size));
    fprintf(stderr, "[boot] work ram %p..%p\n",
            (void *)port_work_ram,
            (void *)(port_work_ram + port_work_ram_size));

    if (peripheralSlot2InitDefault()) {
        printf("[slot2] %s (%lu KB)\n",
               peripheralSlot2GetName(),
               (unsigned long)(peripheralSlot2RamSize() / 1024));
        fprintf(stderr, "[slot2] %s (%lu KB)\n",
                peripheralSlot2GetName(),
                (unsigned long)(peripheralSlot2RamSize() / 1024));
    } else {
        printf("[slot2] none (bare 4MB Main RAM)\n");
        fprintf(stderr, "[slot2] none (bare 4MB Main RAM)\n");
    }

    if (!fatInitDefault()) {
        printf("[fat] ERROR: mount failed!\n");
        fprintf(stderr, "[fat] ERROR: mount failed!\n");
        printf("Enable DLDI + Sync SD to folder:\n");
        printf("  build-nds/sdroot\n");
        nds_platform_halt();
    }

    if (stat("fat:/diablo/vcd.idx", &st) != 0) {
        printf("[fat] ERROR: fat:/diablo/vcd.idx\n");
        fprintf(stderr, "[fat] ERROR: fat:/diablo/vcd.idx missing\n");
        printf("missing! Stage data into:\n");
        printf("  build-nds/sdroot/diablo/\n");
        nds_platform_halt();
    }
    printf("[fat] mounted, vcd.idx %ld B\n", (long)st.st_size);
    fprintf(stderr, "[fat] mounted, vcd.idx %ld B\n", (long)st.st_size);

    {
        FILE *f = fopen("fat:/diablo/boot.log", "w");
        if (f) {
            fputs("[boot] diablo-psx-port NDS (M1B)\n", f);
            fclose(f);
            g_boot_log_ready = 1;
        }
    }

    hostfs_init();
    port_nds_font = 1;
    port_settings_load();
    CdInit();

    printf("[boot] starting GLIB_Main...\n");
    GLIB_Main();

    nds_platform_halt();
    return 0;
}
