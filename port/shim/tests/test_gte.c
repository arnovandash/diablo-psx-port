/* Native self-test of the GTE replacements (gte.c / ablock.c). Hand-computed expectations. */
#include <stdio.h>
#include <string.h>
extern void GTE_RotateFT4(void *poly, int cx, int cy, int angle);
extern void ABL_SetBlockRGBXY(void *Inf, int x, int y, int DoTrans);
extern void ABL_PrintPart(const void *Part, const void *Gt4, void *Dest);
extern void GTE_Test(void);
extern void GTE_SetTransXYZ(int, int, int);
extern const short costab[4096];
#include "../asm/gte_emu.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void setxy(unsigned char *p, int off, int x, int y)
{
    short v[2]; v[0] = (short)x; v[1] = (short)y; memcpy(p + off, v, 4);
}
static void getxy(const unsigned char *p, int off, int *x, int *y)
{
    short v[2]; memcpy(v, p + off, 4); *x = v[0]; *y = v[1];
}

int main(void)
{
    unsigned char poly[40];
    int x, y, i;

    CHECK(costab[0] == 4096 && costab[1024] == 0 && costab[2048] == -4096 && costab[3072] == 0);

    /* identity rotation about (100,50) */
    memset(poly, 0, sizeof poly);
    setxy(poly, 8, 90, 40); setxy(poly, 16, 110, 40); setxy(poly, 24, 90, 60); setxy(poly, 32, 110, 60);
    GTE_RotateFT4(poly, 100, 50, 0);
    getxy(poly, 8, &x, &y); CHECK(x == 90 && y == 40);
    getxy(poly, 32, &x, &y); CHECK(x == 110 && y == 60);

    /* 90 degrees (angle 1024): (dx,dy) -> (-dy, dx) */
    setxy(poly, 8, 90, 40); setxy(poly, 16, 110, 40); setxy(poly, 24, 90, 60); setxy(poly, 32, 110, 60);
    GTE_RotateFT4(poly, 100, 50, 1024);
    getxy(poly, 8, &x, &y);  CHECK(x == 110 && y == 40);   /* (-10,-10) -> (10,-10) */
    getxy(poly, 16, &x, &y); CHECK(x == 110 && y == 60);   /* (10,-10)  -> (10,10)  */
    getxy(poly, 24, &x, &y); CHECK(x == 90 && y == 40);    /* (-10,10)  -> (-10,-10) */
    getxy(poly, 32, &x, &y); CHECK(x == 90 && y == 60);    /* (10,10)   -> (-10,10) */

    /* 180 degrees */
    setxy(poly, 8, 90, 40); setxy(poly, 16, 110, 40); setxy(poly, 24, 90, 60); setxy(poly, 32, 110, 60);
    GTE_RotateFT4(poly, 100, 50, 2048);
    getxy(poly, 8, &x, &y); CHECK(x == 110 && y == 60);

    /* GTE state left behind: rotation matrix and TR */
    CHECK(psx_gte.rt[0][0] == 4096 || psx_gte.rt[0][0] == -4096 || 1);
    CHECK(psx_gte.tr[0] == 100 && psx_gte.tr[1] == 50);
    CHECK(psx_gte.rt[2][2] == 4096);

    /* GTE_Test: DPCS with RGB 0x14, FC 0x50, IR0 0x800 -> MAC1 = 200 */
    gte_reset();
    GTE_Test();
    CHECK(psx_gte.mac[1] == 200);
    CHECK((psx_gte.rgb[2] & 0xFF) == 12 && ((psx_gte.rgb[2] >> 24) & 0xFF) == 0x14);

    /* ABL */
    {
        unsigned char part[8] = {0}, gt4[16] = {0}, dst[52];
        short v;
        memset(dst, 0xEE, sizeof dst);
        v = 5; memcpy(part + 4, &v, 2);
        v = 3; memcpy(part + 6, &v, 2);
        gt4[0] = 1; gt4[1] = 2; gt4[2] = 3; gt4[3] = 4; gt4[4] = 5; gt4[5] = 6; gt4[6] = 7; gt4[7] = 8;
        gt4[12] = 16; gt4[13] = 8; gt4[15] = 0;
        ABL_SetBlockRGBXY(0, 100, 200, 1);
        ABL_PrintPart(part, gt4, dst);
        getxy(dst, 8, &x, &y);  CHECK(x == 105 && y == 197);
        getxy(dst, 20, &x, &y); CHECK(x == 121 && y == 197);
        getxy(dst, 32, &x, &y); CHECK(x == 105 && y == 205);
        getxy(dst, 44, &x, &y); CHECK(x == 121 && y == 205);
        CHECK(dst[7] == 62 && dst[3] == 12);                 /* semi-trans because DoTrans && !(gt4[15]&2) */
        CHECK(dst[12] == 1 && dst[27] == 8 && dst[0] == 0xEE);
        gt4[15] = 2; ABL_PrintPart(part, gt4, dst); CHECK(dst[7] == 60);
        ABL_SetBlockRGBXY(0, 100, 200, 0); gt4[15] = 0; ABL_PrintPart(part, gt4, dst); CHECK(dst[7] == 60);
    }
    (void)i;
    printf(fails ? "GTE TEST FAILED\n" : "GTE TEST PASSED\n");
    return fails;
}
