/* port/shim/asm/gte_emu.c -- see gte_emu.h. */
#include "gte_emu.h"

psx_gte_state psx_gte;

#define FLAG_MAC1_POS 0x40000000u
#define FLAG_MAC2_POS 0x20000000u
#define FLAG_MAC3_POS 0x10000000u
#define FLAG_MAC1_NEG 0x08000000u
#define FLAG_MAC2_NEG 0x04000000u
#define FLAG_MAC3_NEG 0x02000000u
#define FLAG_IR1_SAT  0x01000000u
#define FLAG_IR2_SAT  0x00800000u
#define FLAG_IR3_SAT  0x00400000u
#define FLAG_COL_R    0x00200000u
#define FLAG_COL_G    0x00100000u
#define FLAG_COL_B    0x00080000u
#define FLAG_ERR_MASK 0x7F87E000u

void gte_reset(void)
{
    unsigned char *p = (unsigned char *)&psx_gte;
    unsigned i;
    for (i = 0; i < sizeof psx_gte; i++)
        p[i] = 0;
}

/* LZCR: count of leading bits equal to bit 31 of LZCS */
static int lzcount(unsigned int v)
{
    int n = 0;
    unsigned int top = v & 0x80000000u;
    unsigned int m = 0x80000000u;
    while (n < 32 && (v & m) == top) {
        n++;
        m >>= 1;
    }
    return n;
}

static unsigned int irgb_read(void)
{
    int i;
    unsigned int r = 0;
    for (i = 0; i < 3; i++) {
        int c = psx_gte.ir[i + 1] >> 7;
        if (c < 0) c = 0;
        if (c > 0x1F) c = 0x1F;
        r |= (unsigned)c << (5 * i);
    }
    return r;
}

void gte_mtc2(int reg, unsigned int v)
{
    psx_gte_state *g = &psx_gte;
    switch (reg & 31) {
    case 0: g->vx[0] = (short)v; g->vy[0] = (short)(v >> 16); break;
    case 1: g->vz[0] = (short)v; break;
    case 2: g->vx[1] = (short)v; g->vy[1] = (short)(v >> 16); break;
    case 3: g->vz[1] = (short)v; break;
    case 4: g->vx[2] = (short)v; g->vy[2] = (short)(v >> 16); break;
    case 5: g->vz[2] = (short)v; break;
    case 6: g->rgbc[0] = (unsigned char)v; g->rgbc[1] = (unsigned char)(v >> 8);
            g->rgbc[2] = (unsigned char)(v >> 16); g->rgbc[3] = (unsigned char)(v >> 24); break;
    case 7: g->otz = (unsigned short)v; break;
    case 8: case 9: case 10: case 11: g->ir[(reg & 31) - 8] = (short)v; break;
    case 12: case 13: case 14: g->sxy[(reg & 31) - 12] = v; break;
    case 15: g->sxy[0] = g->sxy[1]; g->sxy[1] = g->sxy[2]; g->sxy[2] = v; break;   /* SXYP push */
    case 16: case 17: case 18: case 19: g->sz[(reg & 31) - 16] = (unsigned short)v; break;
    case 20: case 21: case 22: g->rgb[(reg & 31) - 20] = v; break;
    case 23: g->res1 = v; break;
    case 24: case 25: case 26: case 27: g->mac[(reg & 31) - 24] = (int)v; break;
    case 28: g->ir[1] = (short)((v & 0x1F) << 7); g->ir[2] = (short)(((v >> 5) & 0x1F) << 7);
             g->ir[3] = (short)(((v >> 10) & 0x1F) << 7); break;
    case 29: break;                                  /* ORGB: read only */
    case 30: g->lzcs = v; break;
    case 31: break;                                  /* LZCR: read only */
    }
}

unsigned int gte_mfc2(int reg)
{
    psx_gte_state *g = &psx_gte;
    switch (reg & 31) {
    case 0: return (unsigned)(unsigned short)g->vx[0] | ((unsigned)(unsigned short)g->vy[0] << 16);
    case 1: return (unsigned)(int)g->vz[0];
    case 2: return (unsigned)(unsigned short)g->vx[1] | ((unsigned)(unsigned short)g->vy[1] << 16);
    case 3: return (unsigned)(int)g->vz[1];
    case 4: return (unsigned)(unsigned short)g->vx[2] | ((unsigned)(unsigned short)g->vy[2] << 16);
    case 5: return (unsigned)(int)g->vz[2];
    case 6: return g->rgbc[0] | (g->rgbc[1] << 8) | (g->rgbc[2] << 16) | ((unsigned)g->rgbc[3] << 24);
    case 7: return g->otz;
    case 8: case 9: case 10: case 11: return (unsigned)(int)g->ir[(reg & 31) - 8];
    case 12: case 13: case 14: return g->sxy[(reg & 31) - 12];
    case 15: return g->sxy[2];
    case 16: case 17: case 18: case 19: return g->sz[(reg & 31) - 16];
    case 20: case 21: case 22: return g->rgb[(reg & 31) - 20];
    case 23: return g->res1;
    case 24: case 25: case 26: case 27: return (unsigned)g->mac[(reg & 31) - 24];
    case 28: case 29: return irgb_read();
    case 30: return g->lzcs;
    case 31: return (unsigned)lzcount(g->lzcs);
    }
    return 0;
}

static void set_pair(short *a, short *b, unsigned int v)
{
    *a = (short)v;
    *b = (short)(v >> 16);
}

void gte_ctc2(int reg, unsigned int v)
{
    psx_gte_state *g = &psx_gte;
    int r = reg & 31;
    if (r < 5) {
        short *m = &g->rt[0][0];       /* 0: 11,12  1: 13,21  2: 22,23  3: 31,32  4: 33 */
        if (r == 4) m[8] = (short)v;
        else set_pair(&m[r * 2], &m[r * 2 + 1], v);
    } else if (r < 8) g->tr[r - 5] = (int)v;
    else if (r < 13) {
        short *m = &g->ll[0][0];
        if (r == 12) m[8] = (short)v;
        else set_pair(&m[(r - 8) * 2], &m[(r - 8) * 2 + 1], v);
    } else if (r < 16) g->bk[r - 13] = (int)v;
    else if (r < 21) {
        short *m = &g->lr[0][0];
        if (r == 20) m[8] = (short)v;
        else set_pair(&m[(r - 16) * 2], &m[(r - 16) * 2 + 1], v);
    } else if (r < 24) g->fc[r - 21] = (int)v;
    else {
        switch (r) {
    case 24: g->ofx = (int)v; break;
    case 25: g->ofy = (int)v; break;
    case 26: g->h = (unsigned short)v; break;
    case 27: g->dqa = (short)v; break;
    case 28: g->dqb = (int)v; break;
    case 29: g->zsf3 = (short)v; break;
    case 30: g->zsf4 = (short)v; break;
    case 31:
        g->flag = v & 0x7FFFF000u;
        if (g->flag & FLAG_ERR_MASK)
            g->flag |= 0x80000000u;
        break;
        }
    }
}

unsigned int gte_cfc2(int reg)
{
    psx_gte_state *g = &psx_gte;
    int r = reg & 31;
    if (r < 5) {
        const short *m = &g->rt[0][0];
        if (r == 4) return (unsigned)(int)m[8];
        return (unsigned)(unsigned short)m[r * 2] | ((unsigned)(unsigned short)m[r * 2 + 1] << 16);
    }
    if (r < 8) return (unsigned)g->tr[r - 5];
    if (r < 13) {
        const short *m = &g->ll[0][0];
        if (r == 12) return (unsigned)(int)m[8];
        return (unsigned)(unsigned short)m[(r - 8) * 2] | ((unsigned)(unsigned short)m[(r - 8) * 2 + 1] << 16);
    }
    if (r < 16) return (unsigned)g->bk[r - 13];
    if (r < 21) {
        const short *m = &g->lr[0][0];
        if (r == 20) return (unsigned)(int)m[8];
        return (unsigned)(unsigned short)m[(r - 16) * 2] | ((unsigned)(unsigned short)m[(r - 16) * 2 + 1] << 16);
    }
    if (r < 24) return (unsigned)g->fc[r - 21];
    switch (r) {
    case 24: return (unsigned)g->ofx;
    case 25: return (unsigned)g->ofy;
    case 26: return (unsigned)(int)(short)g->h;     /* hardware bug: H reads back sign extended */
    case 27: return (unsigned)(int)g->dqa;
    case 28: return (unsigned)g->dqb;
    case 29: return (unsigned)(int)g->zsf3;
    case 30: return (unsigned)(int)g->zsf4;
    default: return g->flag;
    }
}

/* ---- arithmetic helpers ------------------------------------------------------------------------- */

typedef long long s64;

/* 44 bit overflow check of accumulator i (0..2 => MAC1..3). */
static s64 chk44(s64 t, int i)
{
    if (t > 0x7FFFFFFFFFFLL)
        psx_gte.flag |= (FLAG_MAC1_POS >> i);
    else if (t < -0x80000000000LL)
        psx_gte.flag |= (FLAG_MAC1_NEG >> i);
    return t;
}

static short sat_ir(int i, int value, int lm)
{
    int lo = lm ? 0 : -0x8000;
    if (value > 0x7FFF) { psx_gte.flag |= (FLAG_IR1_SAT >> i); return 0x7FFF; }
    if (value < lo) {
        /* IR3 saturation sets its flag only for the non-lm edge when the *unshifted* value saturates;
         * for the plain (sf already applied) path used here this is the documented behaviour. */
        psx_gte.flag |= (FLAG_IR1_SAT >> i);
        return (short)lo;
    }
    return (short)value;
}

static unsigned char sat_col(int i, int value)
{
    if (value < 0) { psx_gte.flag |= (FLAG_COL_R >> i); return 0; }
    if (value > 255) { psx_gte.flag |= (FLAG_COL_R >> i); return 255; }
    return (unsigned char)value;
}

static void finish_flag(void)
{
    if (psx_gte.flag & FLAG_ERR_MASK)
        psx_gte.flag |= 0x80000000u;
}

void gte_mvmva(int sf, int mx, int v, int cv, int lm)
{
    psx_gte_state *g = &psx_gte;
    const short (*m)[3];
    int vec[3], tr[3], i, shift = sf ? 12 : 0;

    g->flag = 0;
    switch (mx) {
    case 0: m = (const short (*)[3])g->rt; break;
    case 1: m = (const short (*)[3])g->ll; break;
    default: m = (const short (*)[3])g->lr; break;     /* mx=3 (garbage matrix) is not modelled */
    }
    if (v < 3) { vec[0] = g->vx[v]; vec[1] = g->vy[v]; vec[2] = g->vz[v]; }
    else { vec[0] = g->ir[1]; vec[1] = g->ir[2]; vec[2] = g->ir[3]; }
    switch (cv) {
    case 0: for (i = 0; i < 3; i++) tr[i] = g->tr[i]; break;
    case 1: for (i = 0; i < 3; i++) tr[i] = g->bk[i]; break;
    case 2: for (i = 0; i < 3; i++) tr[i] = g->fc[i]; break;   /* hardware FC bug not modelled */
    default: tr[0] = tr[1] = tr[2] = 0; break;
    }
    for (i = 0; i < 3; i++) {
        s64 t = (s64)tr[i] << 12;
        t = chk44(t + (s64)m[i][0] * vec[0], i);
        t = chk44(t + (s64)m[i][1] * vec[1], i);
        t = chk44(t + (s64)m[i][2] * vec[2], i);
        t >>= shift;                         /* arithmetic shift (floor) */
        g->mac[i + 1] = (int)t;
        g->ir[i + 1] = sat_ir(i, (int)t, lm);
    }
    finish_flag();
}

void gte_dpcs(int sf, int lm)
{
    psx_gte_state *g = &psx_gte;
    int i, shift = sf ? 12 : 0;
    int col[3];

    g->flag = 0;
    for (i = 0; i < 3; i++) {
        s64 base = (s64)g->rgbc[i] << 16;
        s64 t = chk44(((s64)g->fc[i] << 12) - base, i);
        short ir = sat_ir(i, (int)(t >> shift), 0);          /* intermediate IR ignores lm */
        t = chk44(base + (s64)ir * g->ir[0], i) >> shift;
        g->mac[i + 1] = (int)t;
        col[i] = (int)(t >> 4);
        g->ir[i + 1] = sat_ir(i, (int)t, lm);
    }
    g->rgb[0] = g->rgb[1];
    g->rgb[1] = g->rgb[2];
    g->rgb[2] = sat_col(0, col[0]) | ((unsigned)sat_col(1, col[1]) << 8) |
                ((unsigned)sat_col(2, col[2]) << 16) | ((unsigned)g->rgbc[3] << 24);
    finish_flag();
}
