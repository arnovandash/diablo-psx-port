#ifdef DIABLO_PORT   /* clang rejects a tentative static array of unknown bound: give these tables external linkage */
#define DRLG_TBL extern
#else
#define DRLG_TBL static
#endif
/* pregame-overlay data tables (carved into asm/data/drlg_l3_rodata_*.rodata.s, symbol_addrs_pregame.txt) */
extern unsigned char spawntable[15];   /* @0x801486B4 */
extern unsigned char poolsub[15];   /* @0x801486D4 */
DRLG_TBL unsigned char L3ConvTbl[];   /* retail STAT: file-local table */   /* @0x801486E4 */
DRLG_TBL unsigned char L3UP[];   /* retail STAT: file-local table */   /* @0x801486F4 */
DRLG_TBL unsigned char L3DOWN[];   /* retail STAT: file-local table */   /* @0x80148708 */
DRLG_TBL unsigned char L3HOLDWARP[];   /* retail STAT: file-local table */   /* @0x8014871C */
DRLG_TBL unsigned char L3TITE1[];   /* retail STAT: file-local table */   /* @0x80148730 */
DRLG_TBL unsigned char L3TITE2[];   /* retail STAT: file-local table */   /* @0x80148754 */
DRLG_TBL unsigned char L3TITE3[];   /* retail STAT: file-local table */   /* @0x80148778 */
DRLG_TBL unsigned char L3TITE7[];   /* retail STAT: file-local table */   /* @0x8014879C */
DRLG_TBL unsigned char L3TITE8[];   /* retail STAT: file-local table */   /* @0x801487C8 */
DRLG_TBL unsigned char L3TITE9[];   /* retail STAT: file-local table */   /* @0x801487DC */
DRLG_TBL unsigned char L3TITE10[];   /* retail STAT: file-local table */   /* @0x801487F0 */
DRLG_TBL unsigned char L3TITE11[];   /* retail STAT: file-local table */   /* @0x80148804 */
DRLG_TBL unsigned char L3ISLE1[];   /* retail STAT: file-local table */   /* @0x80148818 */
DRLG_TBL unsigned char L3ISLE2[];   /* retail STAT: file-local table */   /* @0x80148828 */
DRLG_TBL unsigned char L3ISLE3[];   /* retail STAT: file-local table */   /* @0x80148838 */
DRLG_TBL unsigned char L3ISLE4[];   /* retail STAT: file-local table */   /* @0x80148848 */
DRLG_TBL unsigned char L3ISLE5[];   /* retail STAT: file-local table */   /* @0x80148858 */
DRLG_TBL unsigned char L3ANVIL[];   /* retail STAT: file-local table */   /* @0x80148864 */

/* main-image small tables reached from DRLG_L3__Fi (content confirmed byte-for-byte against
 * refs/devilution/Source/drlg_l3.cpp's L3TITE12/L3TITE13/L3CREV1-11/L3XTRA1-5; VAs are the real
 * addresses splat carved (D_8011BEEC etc) -- named here for readability, byte-identical either way
 * since verify_asm normalizes %hi/%lo/reloc names). */
DRLG_TBL unsigned char L3TITE12[];   /* retail STAT: file-local table */   /* @0x8011BEEC */
DRLG_TBL unsigned char L3TITE13[];   /* retail STAT: file-local table */   /* @0x8011BEF4 */
DRLG_TBL unsigned char L3CREV1[];   /* retail STAT: file-local table */   /* @0x8011BEFC */
DRLG_TBL unsigned char L3CREV2[];   /* retail STAT: file-local table */   /* @0x8011BF04 */
DRLG_TBL unsigned char L3CREV3[];   /* retail STAT: file-local table */   /* @0x8011BF0C */
DRLG_TBL unsigned char L3CREV4[];   /* retail STAT: file-local table */   /* @0x8011BF14 */
DRLG_TBL unsigned char L3CREV5[];   /* retail STAT: file-local table */   /* @0x8011BF1C */
DRLG_TBL unsigned char L3CREV6[];   /* retail STAT: file-local table */   /* @0x8011BF24 */
DRLG_TBL unsigned char L3CREV7[];   /* retail STAT: file-local table */   /* @0x8011BF2C */
DRLG_TBL unsigned char L3CREV8[];   /* retail STAT: file-local table */   /* @0x8011BF34 */
DRLG_TBL unsigned char L3CREV9[];   /* retail STAT: file-local table */   /* @0x8011BF3C */
DRLG_TBL unsigned char L3CREV10[];   /* retail STAT: file-local table */   /* @0x8011BF44 */
DRLG_TBL unsigned char L3CREV11[];   /* retail STAT: file-local table */   /* @0x8011BF4C */
DRLG_TBL unsigned char L3XTRA1[];   /* retail STAT: file-local table */   /* @0x8011BF54 */
DRLG_TBL unsigned char L3XTRA2[];   /* retail STAT: file-local table */   /* @0x8011BF58 */
DRLG_TBL unsigned char L3XTRA3[];   /* retail STAT: file-local table */   /* @0x8011BF5C */
DRLG_TBL unsigned char L3XTRA4[];   /* retail STAT: file-local table */   /* @0x8011BF60 */
DRLG_TBL unsigned char L3XTRA5[];   /* retail STAT: file-local table */   /* @0x8011BF64 */

/* game-core state (owned by GENDUNG.CPP / ENGINE.CPP, tentative-defined there) */
extern unsigned short dungeon[48][48];   /* @0x800E40C4 */
extern unsigned char *mydflags;   /* @0x8011C0D8 */
extern unsigned char pdungeon[40][40];   /* @0x800E52C4 */
extern unsigned char pMegaTiles[2736];   /* @0x800CECAC */
extern int setpc_x;   /* @0x8011C0E4 */
extern int setpc_y;   /* @0x8011C0E8 */
extern int setpc_w;   /* @0x8011C0EC */
extern int setpc_h;   /* @0x8011C0F0 */
extern unsigned char currlevel;   /* @0x8011C10C */
extern int dminx;   /* @0x8011C0F8 */
extern int dminy;   /* @0x8011C0FC */
extern int dmaxx;   /* @0x8011C100 */
extern int dmaxy;   /* @0x8011C104 */
extern int ViewX;   /* @0x8011C114 */
extern int ViewY;   /* @0x8011C118 */
extern int LvlViewX;   /* @0x8011C12C */
extern int LvlViewY;   /* @0x8011C130 */
extern struct map_info dung_map[112][112];   /* @0x800E7A28 */
