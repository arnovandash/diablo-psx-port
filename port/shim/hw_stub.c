/* port/shim/hw_stub.c -- stub implementations of port/shim/hw.h.
 * REAL IMPLEMENTATION NEEDED LATER: none strictly (these are functional on the host), but the platform
 * layer may want hw_rcnt1_ticks() driven by the emulated frame clock so that timing is deterministic. */
#include "hw.h"

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
static double hw_now_ms(void) { return emscripten_get_now(); }
#elif defined(__NDS__)
#define HW_INTEGER_CLOCK 1   /* no FPU: integer maths */
extern unsigned int nds_platform_ms(void);
#else
#include <time.h>
static double hw_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1.0e6;
}
#endif

unsigned char psx_scratchpad[1024] __attribute__((aligned(16)));

#ifndef HW_INTEGER_CLOCK
static double hw_epoch_ms = -1.0;
#endif

#ifdef HW_INTEGER_CLOCK
unsigned int hw_rcnt1_ticks(void)
{
    static int started;
    static unsigned int epoch;
    unsigned int now = nds_platform_ms();
    if (!started) { started = 1; epoch = now; }
    return (unsigned int)((unsigned long long)(now - epoch) * 15734u / 1000u);
}
#else
unsigned int hw_rcnt1_ticks(void)
{
    double now = hw_now_ms();
    if (hw_epoch_ms < 0.0)
        hw_epoch_ms = now;
    return (unsigned int)(unsigned long long)((now - hw_epoch_ms) * (HW_RCNT1_HZ / 1000.0));
}
#endif

unsigned int hw_rcnt1_value(void) { return hw_rcnt1_ticks() & 0xFFFFu; }
unsigned int hw_irq_stat(void) { return 0; }
void hw_rcnt1_set_mode(unsigned int mode) { (void)mode; }
void hw_debug_break(int code) { (void)code; }
