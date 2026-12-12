/* platform/dbg.c -- host fatal-error reporting. DBG_Error / eacexit / DBG_Halt end up here:
 * print file/line to the console, then park the main loop cleanly (no busy spin, no wasm trap). */
#include <stdio.h>
#include <string.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

static int halted;

void host_report_error(const char *kind, const char *text, const char *file, int line)
{
    printf("[FATAL] %s: file=%s line=%d text=%s\n", kind, file ? file : "(null)", line, text ? text : "(null)");
    fflush(stdout);
}

void host_halt(const char *why)
{
    if (!halted) {
        halted = 1;
        printf("[HALT] %s: game halted\n", why);
        fflush(stdout);
#ifdef __EMSCRIPTEN__
        EM_ASM({ console.log("[HALT] stack:\n" + new Error().stack); });
        EM_ASM({ if (typeof Module.onGameHalt === 'function') Module.onGameHalt(UTF8ToString($0)); }, why);
#endif
    }
#ifdef __EMSCRIPTEN__
    for (;;)
        emscripten_sleep(1000);
#endif
}

extern void port_check_stackmarks(const char *tag);
void host_trace(const char *msg) { printf("[trace] %s\n", msg); fflush(stdout); port_check_stackmarks(msg); }
