/* PREGAME.CPP — Diablo PSX (Climax 1998) reconstruction (PSXSRC).  Overlay-presence probe: the routine
 * only exists in its overlay, so reaching it from the wrong overlay trips the debug message. */
#include "diabpsx_types.h"

#ifdef DIABLO_PORT   /* wasm links require matching signatures (GDEBUG.C is variadic) */
extern "C" void DBG_SendMessage(char *e, ...);
#else
extern "C" void DBG_SendMessage(char *e);
#endif

#line 61
void PreGameOnlyTestRoutine(void)
{
    DBG_SendMessage("You shouldn't get here");
}
