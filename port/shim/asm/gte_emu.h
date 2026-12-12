/* port/shim/asm/gte_emu.h -- minimal software model of the PSX GTE (COP2), just enough for the
 * Climax hand assembly in recon/psxsrc/gte.s and ablock.s.  Semantics follow psx-spx ("GTE" chapter):
 *   - data registers 0..31 (mfc2/mtc2), control registers 0..31 (cfc2/ctc2)
 *   - 1.3.12 fixed point rotation/light/colour matrices (s16 entries, 0x1000 == 1.0)
 *   - 44 bit MAC accumulation with FLAG overflow bits, IR saturation (lm=0: -0x8000..0x7FFF)
 *   - sf selects a result shift of 12 (sf=1) or 0 (sf=0), arithmetic (floor) shift
 * Implemented commands: MVMVA (0x12), DPCS (0x10).  The state is one global, exactly like the single
 * hardware unit.  Anything else (RTPS, NCLIP, ...) is not used by the game and is not provided.
 * The register file is kept bit-exact for the registers the game parks values in (SXY0..2, SZ0..3). */
#ifndef PORT_GTE_EMU_H
#define PORT_GTE_EMU_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct psx_gte_state {
    /* data registers */
    short vx[3], vy[3], vz[3];       /* 0..5   V0..V2 */
    unsigned char rgbc[4];           /* 6      R,G,B,CODE */
    unsigned short otz;              /* 7 */
    short ir[4];                     /* 8..11  IR0..IR3 */
    unsigned int sxy[3];             /* 12..14 SXY0..SXY2 (raw 32 bit, 15 = SXYP mirrors SXY2) */
    unsigned short sz[4];            /* 16..19 SZ0..SZ3 */
    unsigned int rgb[3];             /* 20..22 RGB0..RGB2 colour FIFO */
    unsigned int res1;               /* 23 */
    int mac[4];                      /* 24..27 MAC0..MAC3 */
    unsigned int lzcs;               /* 30 */
    /* control registers */
    short rt[3][3];                  /* 0..4   rotation matrix */
    int tr[3];                       /* 5..7   translation */
    short ll[3][3];                  /* 8..12  light matrix */
    int bk[3];                       /* 13..15 background colour */
    short lr[3][3];                  /* 16..20 light colour matrix */
    int fc[3];                       /* 21..23 far colour */
    int ofx, ofy;                    /* 24, 25 */
    unsigned short h;                /* 26 */
    short dqa;                       /* 27 */
    int dqb;                         /* 28 */
    short zsf3, zsf4;                /* 29, 30 */
    unsigned int flag;               /* 31 */
} psx_gte_state;

extern psx_gte_state psx_gte;

void gte_reset(void);
void gte_mtc2(int reg, unsigned int value);
unsigned int gte_mfc2(int reg);
void gte_ctc2(int reg, unsigned int value);
unsigned int gte_cfc2(int reg);

/* MVMVA: mx 0=RT 1=LL 2=LR 3=garbage matrix, v 0..2=V0..V2 3=IR1..IR3, cv 0=TR 1=BK 2=FC 3=none.
 * (mx=3 and the cv=2 hardware bug are not modelled: the game only uses mx=0, cv=0.) */
void gte_mvmva(int sf, int mx, int v, int cv, int lm);
/* DPCS: depth cue single colour from RGBC, IR0, FC. Pushes the colour FIFO. */
void gte_dpcs(int sf, int lm);

#ifdef __cplusplus
}
#endif
#endif
