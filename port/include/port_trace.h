/* port_trace.h -- bring-up tracing: PORT_TRACE("text") prints "[trace] text" once per call when DIABLO_PORT_TRACE=1.
 * Used at a few boot milestones (SYSI_Init, AppMain, overlay switches); compiled out otherwise. */
#ifndef PORT_TRACE_H
#define PORT_TRACE_H
#if defined(DIABLO_PORT) && defined(DIABLO_PORT_TRACE)
extern "C" void host_trace(const char *msg);
#define PORT_TRACE(m) host_trace(m)
#else
#define PORT_TRACE(m) ((void)0)
#endif

/* DS: where a level load is, for boot.log and the watchdog (platform/nds/source/nds_report.c). */
#if defined(DIABLO_PORT) && defined(__NDS__)
extern "C" void nds_load_stage(const char *name);
extern "C" void nds_load_done(void);
extern "C" void nds_report_int(const char *name, int v);
#define PORT_STAGE(n) nds_load_stage(n)
#define PORT_LOAD_DONE() nds_load_done()
#else
#define PORT_STAGE(n) ((void)0)
#define PORT_LOAD_DONE() ((void)0)
#endif
#endif
