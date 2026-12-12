/* Host stand-in for the Sony SDK header <LIBPRESS.H> (MDEC / libpress), which is not in the repo.
 * Prototypes match third_party/PsyCross/include/psx/libpress.h; defined by PsyCross (software MDEC). */
#ifndef PORT_LIBPRESS_H
#define PORT_LIBPRESS_H
#include "diabpsx_types.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef u_short DECDCTTAB[34816];
void DecDCTReset(int mode);
int DecDCTBufSize(u_long *bs);
int DecDCTvlc(u_long *bs, u_long *buf);
int DecDCTvlcSize(int size);
int DecDCTvlc2(u_long *bs, u_long *buf, DECDCTTAB table);
void DecDCTvlcBuild(u_short *table);
void DecDCTin(u_long *buf, int mode);
void DecDCTout(u_long *buf, int size);
int DecDCTinSync(int mode);
int DecDCToutSync(int mode);
int DecDCTinCallback(void (*func)());
int DecDCToutCallback(void (*func)());
#ifdef __cplusplus
}
#endif
#endif
