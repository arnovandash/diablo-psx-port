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
void ABL_PrintPart(const void *Part, const void *Gt4, void *Dest)
{
    const unsigned char *part = (const unsigned char *)Part;
    const unsigned char *gt4 = (const unsigned char *)Gt4;
    unsigned char *dst = (unsigned char *)Dest;
    short xoff, yoff, v;
    unsigned int w, x, y, x1, y1, code;

    x = psx_gte.sz[0];
    y = psx_gte.sxy[1];
    memcpy(&xoff, part + 4, 2);
    memcpy(&yoff, part + 6, 2);
    x += (unsigned)(int)xoff;
    y -= (unsigned)(int)yoff;

    code = 60;
    if (psx_gte.sxy[2] != 0 && (gt4[15] & 2) == 0)
        code |= 2;
    dst[7] = (unsigned char)code;

    memcpy(&w, gt4 + 0, 4);
    memcpy(dst + 12, &w, 4);
    memcpy(&w, gt4 + 4, 4);
    memcpy(dst + 24, &w, 4);
    memcpy(&v, gt4 + 8, 2);
    memcpy(dst + 36, &v, 2);
    memcpy(&v, gt4 + 10, 2);
    memcpy(dst + 48, &v, 2);

    x1 = x + gt4[12];
    y1 = y + gt4[13];
#define PUT16(off, val) do { unsigned short h_ = (unsigned short)(val); memcpy(dst + (off), &h_, 2); } while (0)
    PUT16(8, x);   PUT16(10, y);
    PUT16(20, x1); PUT16(22, y);
    PUT16(32, x);  PUT16(34, y1);
    PUT16(44, x1); PUT16(46, y1);
#undef PUT16
    dst[3] = 12;
}
