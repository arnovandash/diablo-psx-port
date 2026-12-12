/* Force-included (-include) into every game C++ TU of the host port. Keep this neutral:
 * it only papers over PSX toolchain constructs; semantic changes live under DIABLO_PORT in recon/.
 * Do NOT include <string.h> here: many TUs declare memcpy/memset/strcpy themselves (with unsigned int
 * or unsigned long sizes, both 32-bit) and would clash with libc's size_t prototypes. */
#ifndef PORT_PRELUDE_H
#define PORT_PRELUDE_H

#ifdef __cplusplus
/* gcc 2.7 `bool` is int-sized and mangles as `b`; clang's is 1 byte. A few TUs spell `bool` directly (e.g.
 * InitItems(bool), DrawSpinner(..bool..)), so make it a 4-byte int everywhere (BOOL is int too, see
 * recon/diabpsx_types.h). Only the game C++ is compiled with this prelude, never libc++ headers. */
#define bool int
#endif

#endif
