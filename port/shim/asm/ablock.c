/* port/shim/asm/ablock.c -- C replacement for recon/psxsrc/ablock.s (Climax ABLOCK.MIP).
 *
 * The assembly parks four values in GTE *data* registers used as spare storage between calls:
 *      SXY0 (reg 12) = Inf pointer (never read back), SZ0 (reg 16) = x, SXY1 (reg 13) = y,
 *      SXY2 (reg 14) = DoTrans.
 * We keep the same GTE registers (via the gte_emu register file) so that any intervening GTE traffic
 * (GTE_RotateFT4 does not touch SXY/SZ) behaves like hardware.  SZ0 is 16 bit unsigned, as in hardware. */
#include <string.h>
#include "gte_emu.h"

/* ABL_SetBlockRGBXY(RgbBlockInf *Inf, int x, int y, BOOL DoTrans) */
void ABL_SetBlockRGBXY(void *Inf, int x, int y, int DoTrans)
{
    gte_mtc2(12, (unsigned int)(unsigned long)Inf);
    gte_mtc2(16, (unsigned)x);
    gte_mtc2(13, (unsigned)y);
    gte_mtc2(14, (unsigned)DoTrans);
}

/* ABL_PrintPart(CPart *Part, LittleGt4 *Gt4, POLY_GT4 *Dest)
 * Fills one POLY_GT4 from a block part:
 *   Part (s16 at +4 / +6) = x offset / y offset;  x0 = SZ0 + Part[+4],  y0 = SXY1 - Part[+6]
 *   Gt4: +0 u32 -> Dest+12 (uv0/clut), +4 u32 -> Dest+24 (uv1/tpage), +8 s16 -> Dest+36, +10 s16 -> Dest+48,
 *        +12 u8 = width, +13 u8 = height, +15 u8 bit 1 = "already semi-transparent"
 *   code (Dest+7) = 0x3C (GT4); if DoTrans (SXY2 != 0) and Gt4[15] bit1 clear then code |= 2 (semi-trans)
 *   corners (Dest xy at +8, +20, +32, +44): (x0,y0) (x0+W,y0) (x0,y0+H) (x0+W,y0+H), stored as s16
 *   Dest[3] (tag len) = 12 */
/* All fields are halfword aligned (CPart is 4 byte, LittleGt4 2 byte, POLY_GT4 4 byte aligned). Plain
 * halfword loads and stores: memcpy of a few bytes was a library call here (12 per block part). */
typedef unsigned short __attribute__((__may_alias__)) abl_u16;

#ifdef __NDS__
__attribute__((section(".itcm.text.port_block")))
#endif
void ABL_PrintPart(const void *Part, const void *Gt4, void *Dest)
{
    const abl_u16 *part = (const abl_u16 *)Part;
    const abl_u16 *gtw = (const abl_u16 *)Gt4;
    const unsigned char *gt4 = (const unsigned char *)Gt4;
    abl_u16 *dstw = (abl_u16 *)Dest;
    unsigned char *dst = (unsigned char *)Dest;
    unsigned int x, y, x1, y1, code;

    x = psx_gte.sz[0];
    y = psx_gte.sxy[1];
    x += (unsigned)(int)(short)part[2];
    y -= (unsigned)(int)(short)part[3];

    code = 60;
    if (psx_gte.sxy[2] != 0 && (gt4[15] & 2) == 0)
        code |= 2;
    dst[7] = (unsigned char)code;

    dstw[6] = gtw[0];  dstw[7] = gtw[1];    /* +12: uv0, clut */
    dstw[12] = gtw[2]; dstw[13] = gtw[3];   /* +24: uv1, tpage */
    dstw[18] = gtw[4];                      /* +36: uv2 */
    dstw[24] = gtw[5];                      /* +48: uv3 */

    x1 = x + gt4[12];
    y1 = y + gt4[13];
    dstw[4] = (abl_u16)x;   dstw[5] = (abl_u16)y;
    dstw[10] = (abl_u16)x1; dstw[11] = (abl_u16)y;
    dstw[16] = (abl_u16)x;  dstw[17] = (abl_u16)y1;
    dstw[22] = (abl_u16)x1; dstw[23] = (abl_u16)y1;
    dst[3] = 12;
}
