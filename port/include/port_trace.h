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
#endif
