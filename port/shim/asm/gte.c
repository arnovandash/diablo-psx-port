/* port/shim/asm/gte.c -- C replacement for recon/psxsrc/gte.s (Climax GTE.MIP).
 *
 * Every function drives the software GTE in gte_emu.c with the exact register sequence of the MIPS
 * original, so the GTE state left behind (rotation matrix, TR, V0..V2, MAC/IR, ...) matches the
 * hardware.  Only three of these are reached by the game (psxsrc/block.cpp): GTE_RotateFT4 (used);
 * GTE_SetTransXYZ, Ldv3Vec, GTE_GetCol, GTE_Test and GTE_RotTrans2G4 have no callers in recon but are
 * kept for completeness.
 *
 * Pointers are `void *` here; the PSX structures are accessed at the byte offsets the assembly used so
 * this file does not depend on the C++ struct definitions. */
#include <string.h>
#include "gte_emu.h"

/* costab[i] = round(4096*cos(2*pi*i/4096)), i = 0..4095 */
const short costab[4096] = {
#include "costab.inc"
};

static unsigned int ld32(const void *p, unsigned off)
{
    unsigned int v;
    memcpy(&v, (const unsigned char *)p + off, 4);
    return v;
}

static void st16(void *p, unsigned off, int v)
{
    unsigned short h = (unsigned short)v;
    memcpy((unsigned char *)p + off, &h, 2);
}

/* GTE_SetTransXYZ(x, y, z): TR = (x, y, z).  (ctc2 $4,$5 / $5,$6 / $6,$7) */
void GTE_SetTransXYZ(int x, int y, int z)
{
    gte_ctc2(5, (unsigned)x);
    gte_ctc2(6, (unsigned)y);
    gte_ctc2(7, (unsigned)z);
}

/* Pack the (x,y) halfword pair at poly+off relative to (cx,cy): low half = (x-cx), high half = (y-cy). */
static unsigned int rel_xy(const void *poly, unsigned off, int cx, int cy)
{
    unsigned int w = ld32(poly, off);
    unsigned int hi = (w - ((unsigned)cy << 16)) & 0xFFFF0000u;
    unsigned int lo = (w - (unsigned)cx) & 0xFFFFu;
    return hi | lo;
}

/* GTE_RotateFT4(POLY_FT4 *p, int cx, int cy, int angle)
 * Rotates the four corners (xy at byte offsets 8, 16, 24, 32 of the primitive) about (cx,cy) by
 * angle (4096 units per turn; only the low 12 bits count).  Rotation matrix loaded into RT:
 *      | c -s  0 |       c = costab[a], s = costab[(a + 3072) & 0xFFF] = sin
 *  R = | s  c  0 |       (1.3.12 fixed point)
 *      | 0  0  1 |
 * With TR = (cx, cy) and sf=1: out = cx + ((c*dx - s*dy) >> 12), cy + ((s*dx + c*dy) >> 12) (floor shifts),
 * where (dx,dy) = corner - centre as signed 16 bit.  Results are stored as the low 16 bits.  The first,
 * second, third and fourth corners use V0, V1, V2, V0 as the assembly did. */
void GTE_RotateFT4(void *poly, int cx, int cy, int angle)
{
    unsigned a = (unsigned)angle & 0xFFFu;
    unsigned c = (unsigned short)costab[a];
    unsigned s = (unsigned short)costab[(a + 3072u) & 0xFFFu];
    unsigned int v0, v1, v2, v3;

    gte_ctc2(0, ((0u - s) << 16) | c);      /* RT11 = c, RT12 = -s */
    gte_ctc2(1, s << 16);                   /* RT13 = 0, RT21 = s  */
    gte_ctc2(2, c);                         /* RT22 = c, RT23 = 0  */
    gte_ctc2(3, 0);                         /* RT31 = RT32 = 0     */
    gte_ctc2(4, 4096);                      /* RT33 = 1.0          */

    v0 = rel_xy(poly, 8, cx, cy);
    v1 = rel_xy(poly, 16, cx, cy);
    v2 = rel_xy(poly, 24, cx, cy);
    v3 = rel_xy(poly, 32, cx, cy);

    gte_ctc2(5, (unsigned)cx);              /* TRX */
    gte_ctc2(6, (unsigned)cy);              /* TRY (TRZ untouched) */
    gte_mtc2(7, 0);                         /* OTZ = 0 */
    gte_mtc2(0, v0);
    gte_mtc2(1, 0);
    gte_mvmva(1, 0, 0, 0, 0);
    gte_mtc2(2, v1);
    gte_mtc2(3, 0);
    st16(poly, 8, (int)gte_mfc2(25));
    st16(poly, 10, (int)gte_mfc2(26));
    gte_mvmva(1, 0, 1, 0, 0);
    gte_mtc2(4, v2);
    gte_mtc2(5, 0);
    st16(poly, 16, (int)gte_mfc2(25));
    st16(poly, 18, (int)gte_mfc2(26));
    gte_mvmva(1, 0, 2, 0, 0);
    gte_mtc2(0, v3);
    gte_mtc2(1, 0);
    st16(poly, 24, (int)gte_mfc2(25));
    st16(poly, 26, (int)gte_mfc2(26));
    gte_mvmva(1, 0, 0, 0, 0);
    st16(poly, 32, (int)gte_mfc2(25));
    st16(poly, 34, (int)gte_mfc2(26));
}

/* Ldv3Vec(const int *a, const int *b, const int *c, const int *origin)
 * Loads three int[3] vectors, each minus *origin, into V0, V1, V2 (x/y packed as halfwords, z in VZ). */
void Ldv3Vec(const int *a, const int *b, const int *c, const int *origin)
{
    const int *vec[3];
    int i;
    vec[0] = a; vec[1] = b; vec[2] = c;
    for (i = 0; i < 3; i++) {
        unsigned x = (unsigned)vec[i][0] - (unsigned)origin[0];
        unsigned y = (unsigned)vec[i][1] - (unsigned)origin[1];
        unsigned z = (unsigned)vec[i][2] - (unsigned)origin[2];
        gte_mtc2(i * 2, (y << 16) | x);
        gte_mtc2(i * 2 + 1, z);
    }
}

/* GTE_GetCol(x, y): the original clamps its two arguments to [0,79] / [0,159] in registers and
 * returns without storing anything (a dead stub).  Kept as a no-op. */
void GTE_GetCol(int x, int y)
{
    (void)x;
    (void)y;
}

/* GTE_Test data block (labels RGB, IR0, RGBFC, RGBRES, RES in the .text of gte.s). */
static struct {
    unsigned int rgb, ir0, rgbfc, rgbres, res;
} gte_test_data = { 0x14141414u, 0x00000800u, 0x00000050u, 0u, 0u };

/* GTE_Test(): DPCS self test. RGBC = rgb, IR0 = ir0, FC = (rgbfc, rgbfc, rgbfc); stores RGB0 and MAC1. */
void GTE_Test(void)
{
    gte_mtc2(6, gte_test_data.rgb);
    gte_mtc2(8, gte_test_data.ir0);
    gte_ctc2(21, gte_test_data.rgbfc);
    gte_ctc2(22, gte_test_data.rgbfc);
    gte_ctc2(23, gte_test_data.rgbfc);
    gte_dpcs(1, 0);
    gte_test_data.rgbres = gte_mfc2(20);
    gte_test_data.res = gte_mfc2(25);
}

/* GTE_RotTrans2G4(void *poly, const void *verts)
 * Transforms 4 vertices (8 bytes each: packed xy word + z word, at verts+0/8/16/24) by RT/TR (sf=1)
 * and stores x,y of each at poly+8/20/32/44 (the xy slots of a POLY_GT4, stride 12).  Also writes
 * len=8 to poly[3] and 56 (0x38) to poly[5] exactly as the assembly did (poly[5] looks like a bug in the
 * original, where poly[7] would be the G4 code byte; preserved). */
void GTE_RotTrans2G4(void *poly, const void *verts)
{
    unsigned char *p = (unsigned char *)poly;
    int m1, m2;

    gte_mtc2(0, ld32(verts, 0));
    gte_mtc2(1, ld32(verts, 4));
    gte_mvmva(1, 0, 0, 0, 0);
    gte_mtc2(2, ld32(verts, 8));
    gte_mtc2(3, ld32(verts, 12));
    p[3] = 8;
    p[5] = 56;
    m1 = (int)gte_mfc2(25);
    m2 = (int)gte_mfc2(26);
    gte_mvmva(1, 0, 1, 0, 0);
    st16(poly, 8, m1);
    st16(poly, 10, m2);
    gte_mtc2(4, ld32(verts, 16));
    gte_mtc2(5, ld32(verts, 20));
    m1 = (int)gte_mfc2(25);
    m2 = (int)gte_mfc2(26);
    gte_mvmva(1, 0, 2, 0, 0);
    st16(poly, 20, m1);
    st16(poly, 22, m2);
    gte_mtc2(0, ld32(verts, 24));
    gte_mtc2(1, ld32(verts, 28));
    m1 = (int)gte_mfc2(25);
    m2 = (int)gte_mfc2(26);
    gte_mvmva(1, 0, 0, 0, 0);
    st16(poly, 32, m1);
    st16(poly, 34, m2);
    st16(poly, 44, (int)gte_mfc2(25));
    st16(poly, 46, (int)gte_mfc2(26));
}
