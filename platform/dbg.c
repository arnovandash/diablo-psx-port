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
#ifdef __NDS__
    {
        char buf[160];
        extern void nds_debug_puts(const char *s);
        extern void nds_report_fatal(const char *what);
        snprintf(buf, sizeof buf, "[FATAL] %s: file=%s line=%d text=%s", kind, file ? file : "(null)", line, text ? text : "(null)");
        nds_debug_puts(buf);
        nds_report_fatal(kind);
    }
#endif
}

void host_halt(const char *why)
{
    if (!halted) {
        halted = 1;
        printf("[HALT] %s: game halted\n", why);
        fflush(stdout);
#ifdef __NDS__
        {
            char buf[160];
            extern void nds_debug_puts(const char *s);
            snprintf(buf, sizeof buf, "[HALT] %s: game halted", why);
            nds_debug_puts(buf);
        }
        {
            extern void nds_report_fatal(const char *what);
            nds_report_fatal(why);
        }
#endif
#ifdef __EMSCRIPTEN__
        EM_ASM({ console.log("[HALT] stack:\n" + new Error().stack); });
        EM_ASM({ if (typeof Module.onGameHalt === 'function') Module.onGameHalt(UTF8ToString($0)); }, why);
#endif
    }
#ifdef __EMSCRIPTEN__
    for (;;)
        emscripten_sleep(1000);
#elif defined(__NDS__)
    extern void nds_platform_halt(void);
    nds_platform_halt();
#endif
}

extern void port_check_stackmarks(const char *tag);
void host_trace(const char *msg)
{
    printf("[trace] %s\n", msg);
    fflush(stdout);
#ifdef __NDS__
    {
        char buf[160];
        extern void nds_debug_puts(const char *s);
        snprintf(buf, sizeof buf, "[trace] %s", msg);
        nds_debug_puts(buf);
    }
#endif
    port_check_stackmarks(msg);
}

/* Debug command channel: JS sets Module.dbgCmd (see tools/browse.mjs EVAL=), the game polls it (recon CheckTriggers):
 * 1 = go down one dungeon level (as if the stairs were taken), 2 = go up one level. */
#ifdef __EMSCRIPTEN__
EM_JS(int, port_dbg_poll_js, (void), { var c = (Module.dbgCmd | 0); Module.dbgCmd = 0; return c; });
int port_dbg_poll(void) { return port_dbg_poll_js(); }
#else
int port_dbg_poll(void) { return 0; }
#endif

/* Module.dbgPos = 1: log the player position (world sub-units) every game tick as [pos] ms level worldx worldy mode, to
 * measure walking speed from the browser. */
#ifdef __EMSCRIPTEN__
EM_JS(void, port_dbg_pos_js, (int lvl, int wx, int wy, int mode), { if (Module.dbgPos) console.log('[pos] ' + Math.round(performance.now()) + ' ' + lvl + ' ' + wx + ' ' + wy + ' ' + mode); });
void port_dbg_pos(int lvl, int wx, int wy, int mode) { port_dbg_pos_js(lvl, wx, wy, mode); }
#else
void port_dbg_pos(int lvl, int wx, int wy, int mode) { (void)lvl; (void)wx; (void)wy; (void)mode; }
#endif

/* Debug trace of one integer from the game code: [dbg] name value */
void port_log_int(const char *name, int v) { printf("[dbg] %s %d\n", name, v); }
