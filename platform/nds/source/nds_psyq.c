/* platform/nds/source/nds_psyq.c -- Minimal PsyQ SDK runtime for Nintendo DS (M1B).
 *
 * Implements the PsyQ kernel/IRQ, VSync, LIBGPU OT/primitive builders (with headless
 * DrawOTag stub), LIBPAD/LIBTAP, LIBSPU/SPUAL stubs, MDEC stubs, and PC host I/O stubs
 * on top of nds_main.c helpers and platform/vcd.
 *
 * Kept strictly separate from <nds.h> so PsyQ types never collide with libnds types.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include <libgte.h>
#include <libgpu.h>
#include <libetc.h>
#include <libspu.h>
#include <libpress.h>

#include "vcd/vcd.h"

/* Provided by nds_main.c & nds_gpu.c */
extern unsigned int nds_platform_ms(void);
extern unsigned int nds_platform_vblanks(void);
extern void nds_platform_wait_vblank(void);
extern unsigned short nds_platform_pad_bits(void);
extern void nds_debug_puts(const char *s);
extern void nds_gpu_load_image(int x, int y, int w, int h, const uint16_t *src);
extern void nds_gpu_move_image(int sx, int sy, int w, int h, int dx, int dy);
extern void nds_gpu_store_image(int x, int y, int w, int h, uint16_t *dst);
extern void nds_gpu_clear_image(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b);
extern void nds_gpu_draw_otag(uint32_t ot_addr);

/* ---------------------------------------------------------------------------------------- stub-hit log */
#define MAX_STUBS 256
static const char *stub_names[MAX_STUBS];
static int stub_count;
void host_stub_hit(const char *name)
{
    int i;
    for (i = 0; i < stub_count; i++)
        if (stub_names[i] == name || !strcmp(stub_names[i], name)) return;
    if (stub_count < MAX_STUBS) stub_names[stub_count++] = name;
    printf("[stub] %s\n", name);
    {
        char buf[96];
        snprintf(buf, sizeof buf, "[stub] %s", name);
        nds_debug_puts(buf);
    }
}
#define STUB() host_stub_hit(__func__)

/* ---------------------------------------------------------------------------------------- IRQs & timers */
#define NIRQ 16
static void (*irq_handler[NIRQ])(void);
static double rc2_period_ms;
static double rc2_next_ms;
static unsigned long rc2_target;
static int rc2_running;
static int in_irq;

static void (*vsync_cb)(void);
static unsigned int last_vblank_seen;

/* ---------------------------------------------------------------------------------------- pad state */
static unsigned char *pad_buf0;
static unsigned char *pad_buf1;

static void nds_update_pads(void)
{
    if (pad_buf0) {
        unsigned short bits = nds_platform_pad_bits();
        unsigned short inv = (unsigned short)~bits;
        pad_buf0[0] = 0x00;
        pad_buf0[1] = 0x41;
        pad_buf0[2] = (unsigned char)(inv >> 8);
        pad_buf0[3] = (unsigned char)(inv & 0xff);
    }
    if (pad_buf1) {
        pad_buf1[0] = 0xff;
    }
}

void *InterruptCallback(int irq, void (*func)(void))
{
    void *old = 0;
    if (irq >= 0 && irq < NIRQ) {
        old = (void *)irq_handler[irq];
        irq_handler[irq] = func;
    }
    printf("[irq] InterruptCallback(%d, %p)\n", irq, (void *)func);
    {
        char buf[96];
        snprintf(buf, sizeof buf, "[irq] InterruptCallback(%d, %p)", irq, (void *)func);
        nds_debug_puts(buf);
    }
    return old;
}

long SetRCnt(unsigned long spec, unsigned short target, long mode)
{
    unsigned long ch = spec & 0xffff;
    (void)mode;
    if (ch == 2) {
        rc2_target = target ? target : 0x10000;
        rc2_period_ms = rc2_target * 1000.0 / 4233600.0;
    }
    return ch <= 2;
}

long StartRCnt(unsigned long spec)
{
    unsigned long ch = spec & 0xffff;
    if (ch == 2 && rc2_period_ms > 0) {
        rc2_running = 1;
        rc2_next_ms = (double)nds_platform_ms() + rc2_period_ms;
    }
    return ch <= 2;
}

long StopRCnt(unsigned long spec)
{
    if ((spec & 0xffff) == 2) rc2_running = 0;
    return 1;
}

long ResetRCnt(unsigned long spec)
{
    (void)spec;
    return 1;
}

long GetRCnt(unsigned long spec)
{
    (void)spec;
    return (long)(unsigned long)((double)nds_platform_ms() * 4233.6) & 0xffff;
}

/* ---------------------------------------------------------------------------------------- stack marks */
unsigned int *port_stackmarks[16];
int port_nstackmarks;

void port_register_stackmark(void *stack)
{
    int i;
    for (i = 0; i < port_nstackmarks; i++)
        if (!port_stackmarks[i]) { port_stackmarks[i] = (unsigned int *)stack; return; }
    if (port_nstackmarks < 16) port_stackmarks[port_nstackmarks++] = (unsigned int *)stack;
}

void port_unregister_stackmark(void *stack)
{
    int i;
    for (i = 0; i < port_nstackmarks; i++)
        if (port_stackmarks[i] == (unsigned int *)stack) port_stackmarks[i] = 0;
}

static void check_stackmarks_tag(const char *tag)
{
    int i;
    for (i = 0; i < port_nstackmarks; i++) {
        if (port_stackmarks[i] && *port_stackmarks[i] != 0xabcd0123u) {
            printf("[stackmark] %p clobbered: %08lx (%s)\n",
                   (void *)port_stackmarks[i], (unsigned long)*port_stackmarks[i], tag);
            port_stackmarks[i] = 0;
        }
    }
}

void port_check_stackmarks(const char *tag)
{
    check_stackmarks_tag(tag);
}

unsigned long nds_prof_vsync_calls;
unsigned long nds_prof_spin_calls;
unsigned long nds_prof_irq_calls;
unsigned long nds_prof_rc2_ticks;

void PSX_IrqPoll(void)
{
    double now;
    unsigned int vb;

    nds_prof_irq_calls++;
    check_stackmarks_tag("poll");
    if (in_irq) return;
    in_irq = 1;

    now = (double)nds_platform_ms();
    if (rc2_running && irq_handler[6]) {
        int n = 0;
        while (now >= rc2_next_ms && n < 512) {
            irq_handler[6]();
            nds_prof_rc2_ticks++;
            rc2_next_ms += rc2_period_ms;
            n++;
        }
        if (now >= rc2_next_ms) rc2_next_ms = now + rc2_period_ms;
    }

    vb = nds_platform_vblanks();
    if (vb != last_vblank_seen) {
        last_vblank_seen = vb;
        nds_update_pads();
        if (vsync_cb) vsync_cb();
    }

    vcd_poll();
    in_irq = 0;
}

static void (*drawsync_cb)(void);

void PSX_SpinPoll(int site)
{
    static unsigned long spins;
    nds_prof_spin_calls++;
    spins++;
    if (spins == 5000 || spins == 50000 || (spins > 0 && (spins % 500000) == 0)) {
        char buf[96];
        printf("[spin] site=%d ms=%u vb=%u\n", site, nds_platform_ms(), nds_platform_vblanks());
        snprintf(buf, sizeof buf, "[spin] site=%d ms=%u vb=%u", site, nds_platform_ms(), nds_platform_vblanks());
        nds_debug_puts(buf);
    }
    PSX_IrqPoll();
    DrawSync(0);
}

/* ---------------------------------------------------------------------------------------- VSync / Callback */
int VSyncCallback(void (*f)(void))
{
    int old = (int)(uintptr_t)vsync_cb;
    vsync_cb = f;
    return old;
}

int ResetCallback(void)
{
    /* Preserve vsync_cb if already registered (matches sdk_shim.c / real libetc). */
    return 0;
}

int VSync(int mode)
{
    static int vs_log;
    if (vs_log < 10) {
        char buf[64];
        snprintf(buf, sizeof buf, "[vsync] #%d mode=%d ms=%u vb=%u", ++vs_log, mode, nds_platform_ms(), nds_platform_vblanks());
        nds_debug_puts(buf);
    }
    if (mode < 0) {
        PSX_IrqPoll();
        return (int)nds_platform_vblanks();
    }
    nds_prof_vsync_calls++;
    if (mode == 0) {
        nds_platform_wait_vblank();
        PSX_IrqPoll();
        return (int)nds_platform_vblanks();
    }
    while (mode-- > 0) {
        nds_platform_wait_vblank();
        PSX_IrqPoll();
    }
    return (int)nds_platform_vblanks();
}

/* ---------------------------------------------------------------------------------------- critical sections */
static int crit_depth;
int EnterCriticalSection(void) { crit_depth++; return 1; }
void ExitCriticalSection(void) { if (crit_depth > 0) crit_depth--; }
int SwEnterCriticalSection(void) { return EnterCriticalSection(); }
void SwExitCriticalSection(void) { ExitCriticalSection(); }
void FlushCache(void) { }
void _96_init(void) { }
void _96_remove(void) { }
void ChangeClearPAD(long v) { (void)v; }

/* ---------------------------------------------------------------------------------------- BIOS events */
typedef struct { unsigned long desc; long spec; long mode; long (*func)(void); int open, enabled, flag; } Event;
#define MAXEV 64
static Event events[MAXEV];

long OpenEvent(unsigned long desc, long spec, long mode, long (*func)(void))
{
    int i;
    for (i = 0; i < MAXEV; i++) if (!events[i].open) {
        events[i].desc = desc; events[i].spec = spec; events[i].mode = mode; events[i].func = func;
        events[i].open = 1; events[i].enabled = 0; events[i].flag = 0;
        return 0xF1000000L | i;
    }
    STUB();
    return -1;
}
long CloseEvent(long ev) { int i = ev & 0xff; if (i < MAXEV) events[i].open = 0; return 1; }
long EnableEvent(long ev) { int i = ev & 0xff; if (i < MAXEV) events[i].enabled = 1; return 1; }
long DisableEvent(long ev) { int i = ev & 0xff; if (i < MAXEV) events[i].enabled = 0; return 1; }
long TestEvent(long ev)
{
    int i = ev & 0xff;
    PSX_IrqPoll();
    if (i < MAXEV && events[i].open && events[i].flag) { events[i].flag = 0; return 1; }
    return 0;
}
long WaitEvent(long ev)
{
    while (!TestEvent(ev)) { PSX_IrqPoll(); }
    return 1;
}
void DeliverEvent(unsigned long desc, long spec)
{
    int i;
    for (i = 0; i < MAXEV; i++) {
        if (events[i].open && events[i].enabled && events[i].desc == desc && events[i].spec == spec) {
            if (events[i].mode == 0x1000 && events[i].func) events[i].func();
            else events[i].flag = 1;
        }
    }
}
void UnDeliverEvent(unsigned long desc, long spec) { (void)desc; (void)spec; }

long psx_lseek(long fd, long off, long whence) { (void)fd; (void)off; (void)whence; return -1; }

/* ---------------------------------------------------------------------------------------- LIBPAD / LIBTAP */
void PadInit(int mode) { (void)mode; }

void InitTAP(unsigned char *bufA, long lenA, unsigned char *bufB, long lenB)
{
    (void)lenA; (void)lenB;
    pad_buf0 = bufA;
    pad_buf1 = bufB;
    if (pad_buf0) {
        memset(pad_buf0, 0xff, 34);
        pad_buf0[0] = 0x00;
        pad_buf0[1] = 0x41;
    }
    if (pad_buf1) {
        memset(pad_buf1, 0xff, 34);
    }
}

void StartTAP(void) { nds_update_pads(); }
void StopTAP(void) { }

/* ---------------------------------------------------------------------------------------- LIBGPU (M1B headless) */
static int g_video_mode = MODE_NTSC;
static DISPENV g_disp_env;

int ResetGraph(int mode) { (void)mode; return 0; }
int SetGraphDebug(int level) { (void)level; return 0; }
int SetVideoMode(int mode) { g_video_mode = mode; return mode; }
int GetVideoMode(void) { return g_video_mode; }
void SetDispMask(int mask) { (void)mask; }
void InitGeom(void) { }

DISPENV *SetDefDispEnv(DISPENV *env, int x, int y, int w, int h)
{
    memset(env, 0, sizeof(*env));
    env->disp.x = (short)x; env->disp.y = (short)y;
    env->disp.w = (short)w; env->disp.h = (short)h;
    env->screen.w = 256; env->screen.h = 240;
    return env;
}

DRAWENV *SetDefDrawEnv(DRAWENV *env, int x, int y, int w, int h)
{
    memset(env, 0, sizeof(*env));
    env->clip.x = (short)x; env->clip.y = (short)y;
    env->clip.w = (short)w; env->clip.h = (short)h;
    env->tw.x = 0; env->tw.y = 0; env->tw.w = 0; env->tw.h = 0;
    env->dfe = 1;
    return env;
}

DISPENV *PutDispEnv(DISPENV *env)
{
    if (env) g_disp_env = *env;
    return env;
}

u_short GetClut(int x, int y)
{
    return (u_short)(((y & 0x1ff) << 6) | ((x >> 4) & 0x3f));
}

u_short GetTPage(int tp, int abr, int x, int y)
{
    return (u_short)(((tp & 0x3) << 7) | ((abr & 0x3) << 5) | (((y & 0x100) >> 4)) | (((x & 0x3ff) >> 6)) | (((y & 0x200) << 2)));
}

u_long *ClearOTag(u_long *ot, int n)
{
    int i;
    if (!ot || n <= 0) return ot;
    for (i = 0; i < n - 1; i++) {
        ot[i] = ((u_long)(uintptr_t)&ot[i + 1]) & 0x00ffffffUL;
    }
    ot[n - 1] = 0x00ffffffUL;
    return ot;
}

void AddPrim(void *ot, void *p)
{
    setaddr(p, getaddr(ot));
    setaddr(ot, p);
}

void SetLineF2(LINE_F2 *p) { setLineF2(p); }
void SetPolyFT4(POLY_FT4 *p) { setPolyFT4(p); }

void SetDrawArea(DR_AREA *p, RECT16 *r)
{
    u_long x0 = (u_long)(r->x & 0x3ff), y0 = (u_long)(r->y & 0x1ff);
    u_long x1 = (u_long)((r->x + r->w - 1) & 0x3ff), y1 = (u_long)((r->y + r->h - 1) & 0x1ff);
    setlen(p, 2);
    p->code[0] = 0xe3000000UL | (y0 << 10) | x0;
    p->code[1] = 0xe4000000UL | (y1 << 10) | x1;
}

/* Packs tpage, texture window, draw area and offset like libgpu, so the GX walker can
 * track clipping and the drawing offset. Background fill (isbg) is not encoded. */
void SetDrawEnv(DR_ENV *dr_env, DRAWENV *env)
{
    u_long x0, y0, x1, y1;
    memset(dr_env, 0, sizeof(*dr_env));
    x0 = (u_long)(env->clip.x & 0x3ff);
    y0 = (u_long)(env->clip.y & 0x1ff);
    x1 = (u_long)((env->clip.x + env->clip.w - 1) & 0x3ff);
    y1 = (u_long)((env->clip.y + env->clip.h - 1) & 0x1ff);
    dr_env->code[0] = 0xe1000000UL | (env->tpage & 0x1ff) | ((u_long)(env->dtd & 1) << 9) | ((u_long)(env->dfe & 1) << 10);
    dr_env->code[1] = 0xe2000000UL;
    dr_env->code[2] = 0xe3000000UL | (y0 << 10) | x0;
    dr_env->code[3] = 0xe4000000UL | (y1 << 10) | x1;
    dr_env->code[4] = 0xe5000000UL | (((u_long)env->ofs[1] & 0x7ff) << 11) | ((u_long)env->ofs[0] & 0x7ff);
    setlen(dr_env, 5);
}

void SetDrawLoad(DR_LOAD *p, RECT16 *r)
{
    int words = (r->w * r->h + 1) / 2 + 4;
    if (words <= 16) {
        setlen(p, words);
        p->code[0] = 0xa0000000UL;
        p->code[1] = ((u_long)(u_short)r->x) | (((u_long)(u_short)r->y) << 16);
        p->code[2] = ((u_long)(u_short)r->w) | (((u_long)(u_short)r->h) << 16);
        p->p[words - 4] = 0x01000000UL;
    } else {
        setlen(p, 0);
    }
}

int ClearImage(RECT16 *rect, u_char r, u_char g, u_char b)
{
    if (rect) nds_gpu_clear_image(rect->x, rect->y, rect->w, rect->h, r, g, b);
    return 0;
}
int LoadImage(RECT16 *rect, u_long *p)
{
    if (rect && p) nds_gpu_load_image(rect->x, rect->y, rect->w, rect->h, (const uint16_t *)p);
    return 0;
}
int LoadImage2(RECT16 *rect, u_long *p)
{
    if (rect && p) nds_gpu_load_image(rect->x, rect->y, rect->w, rect->h, (const uint16_t *)p);
    return 0;
}
int MoveImage(RECT16 *rect, int x, int y)
{
    if (rect) nds_gpu_move_image(rect->x, rect->y, rect->w, rect->h, x, y);
    return 0;
}
int StoreImage(RECT16 *rect, u_long *p)
{
    if (rect && p) nds_gpu_store_image(rect->x, rect->y, rect->w, rect->h, (uint16_t *)p);
    return 0;
}

u_int DrawSyncCallback(void (*func)(void))
{
    u_int old = (u_int)(uintptr_t)drawsync_cb;
    drawsync_cb = func;
    return old;
}

int DrawSync(int mode)
{
    (void)mode;
    return 0;
}

void DrawOTag(u_long *p)
{
    nds_gpu_draw_otag((uint32_t)(uintptr_t)p);
    if (drawsync_cb) drawsync_cb();
}

/* ---------------------------------------------------------------------------------------- LIBSPU + PsyX SPUAL */
static unsigned int spu_alloc_ptr = 0x1010;

void SpuInit(void) { }
int SpuInitMalloc(int num, char *top) { (void)num; (void)top; spu_alloc_ptr = 0x1010; return num; }
int SpuMalloc(int size)
{
    unsigned int addr;
    int aligned = (size + 15) & ~15;
    if (aligned < 16) aligned = 16;
    if (spu_alloc_ptr + (unsigned int)aligned > 0x70000U) spu_alloc_ptr = 0x1010;
    addr = spu_alloc_ptr;
    spu_alloc_ptr += (unsigned int)aligned;
    return (int)addr;
}
void SpuFree(unsigned int addr) { (void)addr; }
int SpuSetTransferMode(int mode) { (void)mode; return mode; }
unsigned int SpuSetTransferStartAddr(unsigned int addr) { return addr; }
unsigned int SpuWrite(unsigned char *addr, unsigned int size) { (void)addr; return size; }
unsigned int SpuWrite0(unsigned int size) { return size; }
int SpuIsTransferCompleted(int flag) { (void)flag; return 1; }
void SpuSetCommonAttr(SpuCommonAttr *attr) { (void)attr; }
void SpuSetVoiceAttr(SpuVoiceAttr *arg) { (void)arg; }
static uint8_t  spu_voice_on[24];
static uint32_t spu_voice_start_ms[24];

void SpuSetKey(int on_off, unsigned int voice_bit)
{
    int i;
    uint32_t now = nds_platform_ms();
    for (i = 0; i < 24; i++) {
        if (voice_bit & (1u << i)) {
            if (on_off == SPU_ON) {
                spu_voice_on[i] = 1;
                spu_voice_start_ms[i] = now;
            } else {
                spu_voice_on[i] = 0;
            }
        }
    }
}
void SpuSetKeyOnWithAttr(SpuVoiceAttr *attr)
{
    if (attr) SpuSetKey(SPU_ON, attr->voice);
}
void SpuGetAllKeysStatus(char *status)
{
    int i;
    if (status) {
        for (i = 0; i < 24; i++) status[i] = spu_voice_on[i] ? 1 : 0;
    }
}
int SpuReserveReverbWorkArea(int on_off) { (void)on_off; return 1; }
int SpuSetReverb(int on_off) { (void)on_off; return 0; }
int SpuSetReverbDepth(SpuReverbAttr *attr) { (void)attr; return 0; }
int SpuSetReverbModeParam(SpuReverbAttr *attr) { (void)attr; return 0; }
unsigned int SpuSetReverbVoice(int on_off, unsigned int voice_bit) { (void)on_off; (void)voice_bit; return 0; }

int PsyX_SPUAL_IsVoiceEnded(int idx)
{
    return (idx < 0 || idx >= 24 || !spu_voice_on[idx]) ? 1 : 0;
}
int PsyX_SPUAL_GetPlayedBytes(int idx)
{
    uint32_t elapsed;
    if (idx < 0 || idx >= 24 || !spu_voice_on[idx]) return 0;
    elapsed = nds_platform_ms() - spu_voice_start_ms[idx];
    return (int)((elapsed * 6286u) / 1000u);
}

/* ---------------------------------------------------------------------------------------- MDEC stubs */
void DecDCTReset(int mode) { (void)mode; }
int DecDCTBufSize(u_long *bs) { (void)bs; return 0; }
void DecDCTin(u_long *buf, int mode) { (void)buf; (void)mode; }
void DecDCTout(u_long *buf, int size) { (void)buf; (void)size; }
int DecDCToutCallback(void (*func)()) { (void)func; return 0; }
int DecDCTvlc2(u_long *bs, u_long *buf, DECDCTTAB table) { (void)bs; (void)buf; (void)table; return 0; }
void DecDCTvlcBuild(u_short *table) { (void)table; }

/* ---------------------------------------------------------------------------------------- PC host I/O stubs */
int PCinit(void) { return 0; }
int PCopen(char *name, int flags, int perms) { (void)name; (void)flags; (void)perms; return -1; }
int PCcreat(char *name, int perms) { (void)name; (void)perms; return -1; }
int PCclose(int fd) { (void)fd; return 0; }
int PCread(int fd, char *buff, int len) { (void)fd; (void)buff; (void)len; return -1; }
int PCwrite(int fd, char *buff, int len) { (void)fd; (void)buff; (void)len; return -1; }
int PClseek(int fd, int offset, int mode) { (void)fd; (void)offset; (void)mode; return -1; }

/* ---------------------------------------------------------------------------------------- PsyQ ctype (_ctype_) */
#ifdef _ctype_
#undef _ctype_
#endif
char _ctype_[257];
__attribute__((constructor)) static void ctype_init(void)
{
    int c;
    for (c = 0; c < 256; c++) {
        int f = 0;
        if (c >= 'A' && c <= 'Z') f |= 1;
        if (c >= 'a' && c <= 'z') f |= 2;
        if (c >= '0' && c <= '9') f |= 4;
        if (c == ' ' || (c >= 9 && c <= 13)) f |= 8;
        if ((c > 32 && c < 127) && !(f & 7)) f |= 0x10;
        if (c < 32 || c == 127) f |= 0x20;
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) f |= 0x40;
        if (c == ' ') f |= 0x80;
        _ctype_[c + 1] = (char)f;
    }
}
