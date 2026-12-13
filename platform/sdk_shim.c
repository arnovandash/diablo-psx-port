/* platform/sdk_shim.c -- host equivalents of the PsyQ kernel/library services PsyCross lacks or stubs:
 * interrupt emulation (root counter 2 tick, "interrupt points"), BIOS events, critical sections, root counters,
 * multitap (none), file API, plus a once-per-name stub-hit log.
 *
 * Interrupt model: the PSX code relies on interrupts (timer tick, CD ready) firing while it busy-waits. The host
 * is single threaded, so interrupts are delivered synchronously from PSX_IrqPoll(), which is called from every
 * place the game can wait: VSync (wrapped), gettick(), CD sync/spin loops. Handlers must not block.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#include "vcd/vcd.h"

/* ---------------------------------------------------------------------------------------- stub-hit log */
#define MAX_STUBS 256
static const char *stub_names[MAX_STUBS];
static int stub_count;
void host_stub_hit(const char *name)
{
    int i;
    for (i = 0; i < stub_count; i++) if (stub_names[i] == name || !strcmp(stub_names[i], name)) return;
    if (stub_count < MAX_STUBS) stub_names[stub_count++] = name;
    printf("[stub] %s\n", name);
}
#define STUB() host_stub_hit(__func__)

/* ---------------------------------------------------------------------------------------- time */
static double now_ms(void)
{
#ifdef __EMSCRIPTEN__
    return emscripten_get_now();
#else
    return 0;
#endif
}

/* ---------------------------------------------------------------------------------------- IRQs */
#define NIRQ 16
static void (*irq_handler[NIRQ])(void);
static double rc2_period_ms;      /* 0 = not running */
static double rc2_next_ms;
static unsigned long rc2_target;
static int rc2_running;
static int in_irq;
static unsigned long poll_calls;
static double last_yield_ms;

void *InterruptCallback(int irq, void (*func)(void))
{
    void *old = 0;
    if (irq >= 0 && irq < NIRQ) { old = (void *)irq_handler[irq]; irq_handler[irq] = func; }
    printf("[irq] InterruptCallback(%d, %p)\n", irq, (void *)func);
    return old;
}

long SetRCnt(unsigned long spec, unsigned short target, long mode)
{
    unsigned long ch = spec & 0xffff;
    (void)mode;
    if (ch == 2) { rc2_target = target ? target : 0x10000; rc2_period_ms = rc2_target * 1000.0 / 4233600.0; }
    return ch <= 2;
}
long StartRCnt(unsigned long spec)
{
    unsigned long ch = spec & 0xffff;
    if (ch == 2 && rc2_period_ms > 0) { rc2_running = 1; rc2_next_ms = now_ms() + rc2_period_ms; }
    return ch <= 2;
}
long StopRCnt(unsigned long spec) { if ((spec & 0xffff) == 2) rc2_running = 0; return 1; }
long ResetRCnt(unsigned long spec) { (void)spec; return 1; }
long GetRCnt(unsigned long spec)
{
    /* counters 0/1 only free-run; value is low 16 bits of the pixel/hblank clock */
    (void)spec;
    return (long)(unsigned long)(now_ms() * 4233.6) & 0xffff;
}

/* debug: GSYS_MarkStack records stack marks here; a clobbered mark is reported with the wasm stack of the poller */
unsigned int *port_stackmarks[16];
int port_nstackmarks;
void port_register_stackmark(void *stack) { int i; for (i = 0; i < port_nstackmarks; i++) if (!port_stackmarks[i]) { port_stackmarks[i] = (unsigned int *)stack; return; } if (port_nstackmarks < 16) port_stackmarks[port_nstackmarks++] = (unsigned int *)stack; }
void port_unregister_stackmark(void *stack) { int i; for (i = 0; i < port_nstackmarks; i++) if (port_stackmarks[i] == (unsigned int *)stack) port_stackmarks[i] = 0; }
void port_check_stackmarks(const char *tag) { extern void port_check_marks_impl(const char *); port_check_marks_impl(tag); }
static void check_stackmarks_tag(const char *tag);
static void check_stackmarks(void) { check_stackmarks_tag("poll"); }
void port_check_marks_impl(const char *tag) { check_stackmarks_tag(tag); }
static void check_stackmarks_tag(const char *tag)
{
    int i;
    for (i = 0; i < port_nstackmarks; i++)
        if (port_stackmarks[i] && *port_stackmarks[i] != 0xabcd0123u) {
            printf("[stackmark] %p clobbered: %08x (detected at %s)\n", (void *)port_stackmarks[i], *port_stackmarks[i], tag);
#ifdef __EMSCRIPTEN__
            EM_ASM({ console.log("[stackmark] poller stack:\n" + new Error().stack); });
#endif
            port_stackmarks[i] = 0;
        }
}

void PSX_IrqPoll(void)
{
    double now;
    check_stackmarks();
    if (in_irq) return;
    in_irq = 1;
    now = now_ms();
    if (rc2_running && irq_handler[6]) {
        int n = 0;
        while (now >= rc2_next_ms && n < 512) {
            irq_handler[6]();
            rc2_next_ms += rc2_period_ms;
            n++;
        }
        if (now >= rc2_next_ms) rc2_next_ms = now + rc2_period_ms;   /* dropped ticks (tab was suspended) */
    }
    vcd_poll();
    in_irq = 0;
#ifdef __EMSCRIPTEN__
    /* keep the browser alive during long spin waits: yield about every 8 ms */
    if ((++poll_calls & 0x3f) == 0 && now - last_yield_ms > 8.0) {
        last_yield_ms = now;
        emscripten_sleep(0);
    }
#endif
}

extern char begin_scene_flag;   /* PsyCross: a scene (backbuffer with draws) is open */
extern int DrawSync(int mode);
void PSX_PresentIfPending(void);
static int draws_since_present;
#ifdef __EMSCRIPTEN__
void post_draw_probe(void);
#endif
extern int VSync(int mode);
void PSX_SpinPoll(int site)
{
    static int last_site;
    last_site = site;
    static unsigned spins;
    static unsigned long total;
#ifdef __EMSCRIPTEN__
    /* diagnostic: a spin loop that never ends is a missing interrupt. Dump where we are (wasm stack names). */
    if (++total == 3000 || total == 60000 || total == 1000000)
        EM_ASM({ console.log("[spin] still spinning, call " + $0 + " site line " + $1 + ":\n" + new Error().stack); }, (int)total, site);
#endif
    PSX_IrqPoll();
    PSX_PresentIfPending();
    DrawSync(0);   /* fires the game's DrawSync callback (clears PRIM_BUFFER.Drawing) */
#ifdef __EMSCRIPTEN__
    if ((++spins & 1) == 0) emscripten_sleep(0);   /* vblank/PsyCross callbacks run from the browser event loop */
#endif
}

/* The PsyCross GPU renders synchronously, so the GPU "drawing finished" interrupt (DrawSync callback) is due right
 * after DrawOTag returns. The game relies on it arriving between two flushes (PRIM_BUFFER.Drawing). */
extern void (*drawsync_callback)(void);
extern void __real_DrawOTag(unsigned long *ot);
void __wrap_DrawOTag(unsigned long *ot)
{
    PSX_PresentIfPending();   /* a finished scene is shown before the next frame's draw joins it */
    __real_DrawOTag(ot);
#ifdef __EMSCRIPTEN__
    post_draw_probe();
#endif
    draws_since_present++;
    if (drawsync_callback) drawsync_callback();
}

/* wasm-ld --wrap=VSync: every VSync is an interrupt point. */
extern int __real_VSync(int mode);
extern void PsyX_SPUAL_Update(void);
int __wrap_VSync(int mode)
{
    PSX_IrqPoll();
    PsyX_SPUAL_Update();   /* feed the playing SPU voices from SPU RAM (the vblank timer does it too) */
    PSX_PresentIfPending();
    return __real_VSync(mode);
}

/* Frame presentation: the game flips by switching the display environment (VID_DispEnvSend on the vblank
 * callback). PsyCross only presents (copies the display rectangle of VRAM to the canvas) in PsyX_EndScene, which
 * nothing calls during normal play, so end the scene whenever a new display environment is put. */
extern void PsyX_EndScene(void);
static volatile int present_pending;
extern void PsyX_UpdateInput(void);
#ifdef __EMSCRIPTEN__
/* Debug probe (Module.presentProbe = 1): mean brightness of the left title flame region of every presented frame, with the
 * number of DrawOTag calls since the previous present. Read in the same task as the GL draw, before compositing. */
extern struct { short x, y, w, h; } activeDispEnv, activeDrawEnv;
EM_JS(void, post_draw_probe, (void), {
  /* Module.blackProbe: brightness of the canvas right after a DrawOTag (before the present), kept for the black frame report */
  if (!Module.blackProbe) return;
  var cv = Module.canvas || document.getElementById('canvas');
  if (!Module._pp2) { Module._pp2 = document.createElement('canvas'); Module._pp2.width = 40; Module._pp2.height = 30; }
  var x = Module._pp2.getContext('2d', { willReadFrequently: true });
  x.drawImage(cv, 0, 0, 40, 30);
  var d = x.getImageData(0, 0, 40, 30).data, t = 0;
  for (var i = 0; i < d.length; i += 4) t += d[i] + d[i + 1] + d[i + 2];
  Module._postv = Math.round(t / 1200 / 3 * 10) / 10;
});
EM_JS(void, present_probe, (int draws, int dispx, int drawx), {
  if (Module.blackProbe) {
    /* black frame detector for gameplay (Module.blackProbe = 1): mean brightness of the whole canvas at every present;
     * a frame under 10 percent of the running average while the picture is normally lit counts as black. */
    var cv = Module.canvas || document.getElementById('canvas');
    if (!Module._bp) { Module._bp = document.createElement('canvas'); Module._bp.width = 40; Module._bp.height = 30; Module.presents = 0; Module.blackFrames = 0; Module._bavg = 0; }
    var bx = Module._bp.getContext('2d', { willReadFrequently: true });
    bx.drawImage(cv, 0, 0, Module._bp.width, Module._bp.height);
    var bd = bx.getImageData(0, 0, 40, 30).data, bt = 0;
    for (var j = 0; j < bd.length; j += 4) bt += bd[j] + bd[j + 1] + bd[j + 2];
    var bv = bt / (bd.length / 4) / 3;
    Module.presents++;
    if (Module._bavg > 12 && bv < Module._bavg * 0.1) { Module.blackFrames++; console.log('[black] frame ' + Module.presents + ' brightness ' + bv.toFixed(1) + ' (avg ' + Math.round(Module._bavg) + ') draws ' + draws + ' dispx ' + dispx + ' drawx ' + drawx + ' post-draw ' + Module._postv); }
    else Module._bavg = Module._bavg ? Module._bavg * 0.9 + bv * 0.1 : bv;
    if (Module.presents % 600 == 0) console.log('[blackprobe] presents ' + Module.presents + ' black ' + Module.blackFrames + ' avg ' + Math.round(Module._bavg));
  }
  if (!Module.presentProbe) return;
  var c = Module.canvas || document.getElementById('canvas');
  if (!Module._pp) { Module._pp = document.createElement('canvas'); Module._pp.width = 130; Module._pp.height = 170; Module._ppn = 0; Module._ppt = performance.now(); }
  var x = Module._pp.getContext('2d', { willReadFrequently: true });
  x.drawImage(c, 50, 230, 130, 170, 0, 0, 130, 170);
  var d = x.getImageData(0, 0, 130, 170).data, t = 0;
  for (var i = 0; i < d.length; i += 4) t += d[i] + d[i + 1] + d[i + 2];
  var v = Math.round(t / (d.length / 4) / 3 * 10) / 10;
  (Module._pl = Module._pl || []).push([Math.round(performance.now() - Module._ppt), v, draws, dispx, drawx]);
  /* flash detector: a steady picture (title flames) that suddenly shows a frame much brighter than the running average */
  Module._steady = (Module._avg > 17) ? (Module._steady | 0) + 1 : 0;
  if (Module._steady > 120 && v > Module._avg * 1.6) { Module.flashes = (Module.flashes | 0) + 1; console.log('[flash] frame brightness ' + v + ' (avg ' + Math.round(Module._avg) + ')'); }
  Module._avg = Module._avg ? Module._avg * 0.9 + v * 0.1 : v;
  if (Module._pl.length >= 120) { console.log('[probe] ' + JSON.stringify(Module._pl)); Module._pl = []; }
});
#endif
/* A flip (PutDispEnv, from the vblank callback) only presents once a scene exists: PsyCross presents the backbuffer
 * of the scene opened by DrawOTag, and the game's own order is flip, then draw the next frame. Presenting on the flip
 * alone (nothing drawn yet) consumed the flip without showing anything, and the frame drawn right after was then
 * merged with the next one into a single present: a skipped frame and a duplicate about every 0.4 s. */
void PSX_PresentIfPending(void)
{
    static int input_polled;
    if (!present_pending) return;
    if (!begin_scene_flag) {
        if (!input_polled) { input_polled = 1; PsyX_UpdateInput(); }   /* the PSX BIOS pad driver samples once per vblank */
        return;
    }
    if (!input_polled) PsyX_UpdateInput();
    input_polled = 0;
    present_pending = 0;
    PsyX_EndScene();
#ifdef __EMSCRIPTEN__
    present_probe(draws_since_present, activeDispEnv.x, activeDrawEnv.x);
#endif
    draws_since_present = 0;
}
extern void *__real_PutDispEnv(void *env);
void *__wrap_PutDispEnv(void *env)
{
    void *r = __real_PutDispEnv(env);
    present_pending = 1;   /* runs from the vblank callback: no asyncify sleeps allowed here, present on the main stack */
    return r;
}

/* PsyCross' ResetCallback clears the VSync callback; the game installs it (VID_OpenModule) before calling
 * ResetCallback (SYSI_Init) and expects it to survive, as on the real libetc. */
extern int __real_ResetCallback(void);
extern int VSyncCallback(void (*f)(void));
int __wrap_ResetCallback(void)
{
    int cb = VSyncCallback(0);
    int r = __real_ResetCallback();
    VSyncCallback((void (*)(void))cb);
    return r;
}

/* ---------------------------------------------------------------------------------------- critical sections */
static int crit_depth;
int EnterCriticalSection(void) { crit_depth++; return 1; }
void ExitCriticalSection(void) { if (crit_depth > 0) crit_depth--; }
int SwEnterCriticalSection(void) { return EnterCriticalSection(); }
void SwExitCriticalSection(void) { ExitCriticalSection(); }
void FlushCache(void) { }
long GetSp(void) { return 0; }
long SetSp(unsigned long sp) { (void)sp; STUB(); return 0; }
long GetGp(void) { return 0; }
void _96_init(void) { }
void _96_remove(void) { }
void ChangeClearPAD(long v) { (void)v; }
long ChangeClearRCnt(long t, long m) { (void)t; (void)m; return 0; }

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
    STUB(); return -1;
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
    for (i = 0; i < MAXEV; i++)
        if (events[i].open && events[i].enabled && events[i].desc == desc && events[i].spec == spec) {
            if (events[i].mode == 0x1000 && events[i].func) events[i].func();   /* EvMdINTR */
            else events[i].flag = 1;
        }
}
void UnDeliverEvent(unsigned long desc, long spec) { (void)desc; (void)spec; }

/* Memory card and BIOS file API: platform/memcard_host.c (files in the hostfs store). */
long psx_lseek(long fd, long off, long whence) { (void)fd; (void)off; (void)whence; return -1; }

/* ---------------------------------------------------------------------------------------- libtap / libetc pad */
extern void PadInitDirect(unsigned char *pad1, unsigned char *pad2);
extern void PadStartCom(void);
void InitTAP(unsigned char *bufA, long lenA, unsigned char *bufB, long lenB)
{
    (void)lenA; (void)lenB;
    PadInitDirect(bufA, bufB);   /* single pads, PADRAW layout (34 byte buffers) */
}
void StartTAP(void) { PadStartCom(); }
void StopTAP(void) { }
/* PadInit (libetc) is a PsyCross stub; libpad does the work via InitTAP above. */

/* ---------------------------------------------------------------------------------------- SPU */
/* SpuWrite0 and the SPU allocator are real now (PsyCross patch 0007) */

/* ---------------------------------------------------------------------------------------- PsyCross internals */
void PsyX_CDStream_Stop(void) { }

/* ---------------------------------------------------------------------------------------- PsyQ ctype (_ctype_) */
/* PsyQ 4.0 ctype.h: (_ctype_ + 1)[c]: _U 1, _L 2, _N 4, _S 8, _P 0x10, _C 0x20, _X 0x40, _B 0x80 */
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
