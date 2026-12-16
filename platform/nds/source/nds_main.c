/* platform/nds/source/nds_main.c -- Nintendo DS entry point, hardware timers, DLDI/FAT,
 * Slot-2 probe, and bottom-screen debug console.
 *
 * Kept strictly separate from PsyQ headers (<libgpu.h>, etc.) so libnds types do not
 * collide with PsyQ types.
 */
#include <nds.h>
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

int port_play_fmv = 0;

static volatile uint32_t g_ms_ticks = 0;
static volatile uint32_t g_vblanks = 0;

static void ms_timer_isr(void)
{
    g_ms_ticks++;
}

extern void nds_gpu_vblank(void);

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
    /* The DS has no L2/R2: the left third of the touch screen is L2, the right third R2
     * (interim until the M3 touch UI draws real buttons). */
    {
        /* debug: a tap on the middle third dumps the next frame's primitives to boot.log */
        extern volatile int nds_gpu_dump_request;
        static int was_mid = 0;
        int mid = 0;
        if (k & KEY_TOUCH) {
            touchPosition tp;
            touchRead(&tp);
            if (tp.px < 86)        p |= (1 << 0); /* PADL2 */
            else if (tp.px >= 170) p |= (1 << 1); /* PADR2 */
            else mid = 1;
        }
        if (mid && !was_mid) nds_gpu_dump_request = 1;
        was_mid = mid;
    }
    return p;
}

static int g_boot_log_ready = 0;

void nds_boot_log(const char *s)
{
    if (g_boot_log_ready) {
        FILE *f = fopen("fat:/diablo/boot.log", "a");
        if (f) {
            fputs(s, f);
            fputc('\n', f);
            fclose(f);
        }
    }
}

void nds_debug_puts(const char *s)
{
    fputs(s, stderr);
    fputc('\n', stderr);
    fflush(stderr);
    nds_boot_log(s);
}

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
    consoleDebugInit(DebugDevice_NOCASH);
    nds_gpu_init();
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
