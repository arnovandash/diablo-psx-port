/* port/include/port_c.h -- force-included (-include) into every C translation unit of the host port
 * (recon/glibdev, recon/eaclib and port/shim).  Deliberately tiny: the C layers compile as gnu89 with only
 * the per-file GLIB_TEXT / LIBTEXT section attributes, which are accepted by clang for wasm.  Semantic
 * changes live under DIABLO_PORT in recon/.  Add shared C-side prelude declarations here. */
#ifndef PORT_C_H
#define PORT_C_H

#ifndef DIABLO_PORT
#define DIABLO_PORT 1
#endif

/* wasm signature adapters (renames X -> X__c in the C sources; port/shim/sigfix.c exports X) */
#include "port/shim/sigfix.h"

#endif /* PORT_C_H */
