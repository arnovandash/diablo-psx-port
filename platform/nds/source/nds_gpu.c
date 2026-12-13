/* platform/nds/source/nds_gpu.c -- Nintendo DS 3D GX backend for Diablo PSX.
 *
 * Implements a sparse 32 KB-page PS1 VRAM shadow (for bare 4 MB Main RAM),
 * 512 KB 3D Texture VRAM LRU cache (VRAM_A..D), 64 KB Palette VRAM cache (VRAM_E),
 * and an Ordering Table (DrawOTag) walker emitting primitives to the DS 3D GX engine.
 *
 * Kept strictly separate from PsyQ headers (<libgpu.h>, etc.).
 */
#include <nds.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

extern void nds_debug_puts(const char *s);
extern unsigned int nds_platform_ms(void);
static uint32_t frame_li_ms = 0;

/* ---------------------------------------------------------------------------------------- PS1 VRAM shadow */
/* 1024x512 halfwords = 32 pages of 64x256 halfwords (32 KB each). */
#define VRAM_PAGES_X  16
#define VRAM_PAGES_Y  2
#define VRAM_NPAGES   (VRAM_PAGES_X * VRAM_PAGES_Y)
#define PAGE_W        64
#define PAGE_H        256
#define PAGE_BYTES    (PAGE_W * PAGE_H * 2)

static uint16_t *vram_pages[VRAM_NPAGES];
static uint32_t  page_gen[VRAM_NPAGES];
static uint16_t  clut_row_gen[512];
static uint32_t  pages_alloced = 0;
static uint32_t  oom_logged = 0;
static uint32_t  frame_load_images = 0;

static inline int in_ps1_fb(int x, int y, int w, int h)
{
    return (x >= 0 && (x + w) <= 640 && y >= 0 && (y + h) <= 240);
}

static uint16_t *get_or_alloc_page(int idx)
{
    if (!vram_pages[idx]) {
        vram_pages[idx] = (uint16_t *)calloc(1, PAGE_BYTES);
        if (!vram_pages[idx]) {
            if (!(oom_logged & (1u << idx))) {
                char buf[64];
                oom_logged |= (1u << idx);
                snprintf(buf, sizeof buf, "[gpu] OOM vram page %d (alloced=%lu)", idx, (unsigned long)pages_alloced);
                nds_debug_puts(buf);
            }
            return NULL;
        }
        pages_alloced++;
    }
    return vram_pages[idx];
}

static inline uint16_t shadow_read_u16(int x, int y)
{
    int rx = x & 1023;
    int ry = y & 511;
    int idx = (ry >> 8) * VRAM_PAGES_X + (rx >> 6);
    uint16_t *pg = vram_pages[idx];
    if (!pg) return 0;
    return pg[(ry & 255) * PAGE_W + (rx & 63)];
}

static inline void shadow_write_u16(int x, int y, uint16_t val)
{
    int rx = x & 1023;
    int ry = y & 511;
    int idx = (ry >> 8) * VRAM_PAGES_X + (rx >> 6);
    uint16_t *pg = get_or_alloc_page(idx);
    if (!pg) return;
    pg[(ry & 255) * PAGE_W + (rx & 63)] = val;
}

void nds_gpu_load_image(int x, int y, int w, int h, const uint16_t *src)
{
    int row, col;
    uint32_t t0;
    if (!src || w <= 0 || h <= 0) return;
    if (in_ps1_fb(x, y, w, h)) return;
    frame_load_images++;
    t0 = nds_platform_ms();

    for (row = 0; row < h; row++) {
        int ry = (y + row) & 511;
        const uint16_t *srow = src + row * w;
        clut_row_gen[ry]++;
        col = 0;
        while (col < w) {
            int rx = (x + col) & 1023;
            int pg_x = rx >> 6;
            int pg_y = ry >> 8;
            int idx = pg_y * VRAM_PAGES_X + pg_x;
            int off_x = rx & 63;
            int chunk = PAGE_W - off_x;
            if (chunk > w - col) chunk = w - col;
            uint16_t *pg = get_or_alloc_page(idx);
            if (pg) {
                memcpy(&pg[(ry & 255) * PAGE_W + off_x], srow + col, (size_t)chunk * 2);
                page_gen[idx]++;
            }
            col += chunk;
        }
    }
    frame_li_ms += nds_platform_ms() - t0;
}

void nds_gpu_move_image(int sx, int sy, int w, int h, int dx, int dy)
{
    int row, col;
    if (w <= 0 || h <= 0) return;
    if (in_ps1_fb(dx, dy, w, h)) return;

    for (row = 0; row < h; row++) {
        int rsy = (sy + row) & 511;
        int rdy = (dy + row) & 511;
        clut_row_gen[rdy]++;
        for (col = 0; col < w; col++) {
            uint16_t v = shadow_read_u16(sx + col, rsy);
            shadow_write_u16(dx + col, rdy, v);
        }
        /* Bump page_gen for touched destination pages */
        for (col = 0; col < w; ) {
            int rx = (dx + col) & 1023;
            int idx = (rdy >> 8) * VRAM_PAGES_X + (rx >> 6);
            int step = PAGE_W - (rx & 63);
            page_gen[idx]++;
            col += step;
        }
    }
}

void nds_gpu_clear_image(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b)
{
    uint16_t c;
    int row, col;
    if (w <= 0 || h <= 0) return;
    if (in_ps1_fb(x, y, w, h)) return;
    c = (uint16_t)((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10));
    for (row = 0; row < h; row++) {
        int ry = (y + row) & 511;
        clut_row_gen[ry]++;
        for (col = 0; col < w; col++) {
            shadow_write_u16(x + col, ry, c);
        }
        for (col = 0; col < w; ) {
            int rx = (x + col) & 1023;
            int idx = (ry >> 8) * VRAM_PAGES_X + (rx >> 6);
            int step = PAGE_W - (rx & 63);
            page_gen[idx]++;
            col += step;
        }
    }
}

/* ---------------------------------------------------------------------------------------- 3D Texture Cache */
/* VRAM_A..D = 512 KB total as a unified pool of 16 x 32 KB slots:
 *   4bpp uses 1 slot  (32 KB, 0x8000)
 *   8bpp uses 2 contiguous slots (64 KB, 0x10000)
 */
#define N_TEX_SLOTS 16

enum {
    TEX_FREE = 0,
    TEX_4BPP = 1,
    TEX_8BPP_HEAD = 2,
    TEX_8BPP_TAIL = 3
};

typedef struct {
    uint8_t  mode;
    uint8_t  tx, ty;
    uint32_t gen;
    uint32_t gen2; /* second page for 8bpp */
    uint32_t last_used;
} TexSlot;

static TexSlot tex_slots[N_TEX_SLOTS];

static uint32_t frame_num = 0;
static uint32_t frame_tex4_up = 0;
static uint32_t frame_tex8_up = 0;
static uint32_t frame_pal_uploads = 0;
static uint32_t frame_dr_loads = 0;
static uint32_t frame_used_t4 = 0;
static uint32_t frame_used_t8 = 0;

static inline uint32_t slot_eff_last_used(int i)
{
    uint8_t m = tex_slots[i].mode;
    if (m == TEX_FREE) return 0;
    if (m == TEX_8BPP_TAIL && i > 0) return tex_slots[i - 1].last_used;
    return tex_slots[i].last_used;
}

static inline void vram_copy_u16(volatile uint16_t *dst, const uint16_t *src, int count_u16)
{
    const uint32_t *s32 = (const uint32_t *)src;
    volatile uint32_t *d32 = (volatile uint32_t *)dst;
    int n32 = count_u16 >> 1;
    while (n32--) *d32++ = *s32++;
}

static inline void vram_zero_u16(volatile uint16_t *dst, int count_u16)
{
    volatile uint32_t *d32 = (volatile uint32_t *)dst;
    int n32 = count_u16 >> 1;
    while (n32--) *d32++ = 0;
}

static void tex_vram_banks_lcd(uint32_t offset, uint32_t size)
{
    uint32_t end = offset + size;
    if (offset < 0x20000u) vramSetBankA(VRAM_A_LCD);
    if (end > 0x20000u && offset < 0x40000u) vramSetBankB(VRAM_B_LCD);
    if (end > 0x40000u && offset < 0x60000u) vramSetBankC(VRAM_C_LCD);
    if (end > 0x60000u) vramSetBankD(VRAM_D_LCD);
}

static void tex_vram_banks_restore(uint32_t offset, uint32_t size)
{
    uint32_t end = offset + size;
    if (offset < 0x20000u) vramSetBankA(VRAM_A_TEXTURE_SLOT0);
    if (end > 0x20000u && offset < 0x40000u) vramSetBankB(VRAM_B_TEXTURE_SLOT1);
    if (end > 0x40000u && offset < 0x60000u) vramSetBankC(VRAM_C_TEXTURE_SLOT2);
    if (end > 0x60000u) vramSetBankD(VRAM_D_TEXTURE_SLOT3);
}

static uint32_t get_tex_offset(int tp, int tx, int ty)
{
    int i, best;
    if (tp == 0) {
        int pg = ty * VRAM_PAGES_X + tx;
        uint32_t g = page_gen[pg];
        uint32_t best_lu;
        for (i = 0; i < N_TEX_SLOTS; i++) {
            if (tex_slots[i].mode == TEX_4BPP && tex_slots[i].tx == tx && tex_slots[i].ty == ty) {
                if (tex_slots[i].gen == g) {
                    tex_slots[i].last_used = frame_num;
                    return (uint32_t)i * 0x8000u;
                }
                best = i;
                goto upload4;
            }
        }
        best = 0;
        best_lu = slot_eff_last_used(0);
        for (i = 1; i < N_TEX_SLOTS; i++) {
            uint32_t lu = slot_eff_last_used(i);
            if (lu < best_lu) {
                best_lu = lu;
                best = i;
            }
        }
upload4:
        if (tex_slots[best].mode == TEX_8BPP_HEAD) tex_slots[best + 1].mode = TEX_FREE;
        else if (tex_slots[best].mode == TEX_8BPP_TAIL) tex_slots[best - 1].mode = TEX_FREE;

        tex_slots[best].mode = TEX_4BPP;
        tex_slots[best].tx = (uint8_t)tx;
        tex_slots[best].ty = (uint8_t)ty;
        tex_slots[best].gen = g;
        tex_slots[best].last_used = frame_num;
        {
            uint32_t off = (uint32_t)best * 0x8000u;
            volatile uint16_t *dst = (volatile uint16_t *)(0x06800000u + off);
            tex_vram_banks_lcd(off, 0x8000u);
            if (vram_pages[pg]) {
                vram_copy_u16(dst, vram_pages[pg], PAGE_BYTES / 2);
            } else {
                vram_zero_u16(dst, PAGE_BYTES / 2);
            }
            tex_vram_banks_restore(off, 0x8000u);
            frame_tex4_up++;
            return off;
        }
    } else {
        int tx2 = (tx + 1) & 15;
        int pg1 = ty * VRAM_PAGES_X + tx;
        int pg2 = ty * VRAM_PAGES_X + tx2;
        uint32_t g1 = page_gen[pg1];
        uint32_t g2 = page_gen[pg2];
        uint32_t best_lu;
        for (i = 0; i < N_TEX_SLOTS - 1; i++) {
            if (tex_slots[i].mode == TEX_8BPP_HEAD && tex_slots[i].tx == tx && tex_slots[i].ty == ty) {
                if (tex_slots[i].gen == g1 && tex_slots[i].gen2 == g2) {
                    tex_slots[i].last_used = frame_num;
                    return (uint32_t)i * 0x8000u;
                }
                best = i;
                goto upload8;
            }
        }
        best = 0;
        {
            uint32_t lu0 = slot_eff_last_used(0);
            uint32_t lu1 = slot_eff_last_used(1);
            best_lu = (lu0 > lu1) ? lu0 : lu1;
        }
        for (i = 1; i < N_TEX_SLOTS - 1; i++) {
            uint32_t lu0 = slot_eff_last_used(i);
            uint32_t lu1 = slot_eff_last_used(i + 1);
            uint32_t lu = (lu0 > lu1) ? lu0 : lu1;
            if (lu < best_lu) {
                best_lu = lu;
                best = i;
            }
        }
upload8:
        if (tex_slots[best].mode == TEX_8BPP_TAIL) tex_slots[best - 1].mode = TEX_FREE;
        if (tex_slots[best + 1].mode == TEX_8BPP_HEAD) tex_slots[best + 2].mode = TEX_FREE;

        tex_slots[best].mode = TEX_8BPP_HEAD;
        tex_slots[best].tx = (uint8_t)tx;
        tex_slots[best].ty = (uint8_t)ty;
        tex_slots[best].gen = g1;
        tex_slots[best].gen2 = g2;
        tex_slots[best].last_used = frame_num;
        tex_slots[best + 1].mode = TEX_8BPP_TAIL;
        tex_slots[best + 1].tx = 0;
        tex_slots[best + 1].ty = 0;
        tex_slots[best + 1].gen = 0;
        tex_slots[best + 1].gen2 = 0;
        tex_slots[best + 1].last_used = 0;
        {
            uint32_t off = (uint32_t)best * 0x8000u;
            volatile uint16_t *dst = (volatile uint16_t *)(0x06800000u + off);
            const uint16_t *p1 = vram_pages[pg1];
            const uint16_t *p2 = vram_pages[pg2];
            int r;
            tex_vram_banks_lcd(off, 0x10000u);
            for (r = 0; r < 256; r++) {
                if (p1) vram_copy_u16(dst, p1 + r * PAGE_W, PAGE_W);
                else    vram_zero_u16(dst, PAGE_W);
                dst += PAGE_W;
                if (p2) vram_copy_u16(dst, p2 + r * PAGE_W, PAGE_W);
                else    vram_zero_u16(dst, PAGE_W);
                dst += PAGE_W;
            }
            tex_vram_banks_restore(off, 0x10000u);
            frame_tex8_up++;
            return off;
        }
    }
}

/* ---------------------------------------------------------------------------------------- 3D Palette Cache */
/* VRAM_E = 64 KB (0x06880000):
 *   4bpp CLUTs: 1024 x 32 B = 32 KB (0x0000..0x7FFF)
 *   8bpp CLUTs:   64 x 512 B = 32 KB (0x8000..0xFFFF)
 */
#define N_PAL4 1024
#define N_PAL8 64

typedef struct {
    uint16_t clut;
    uint16_t row_gen;
    uint32_t last_used;
    uint8_t  color0_trans;
} PalSlot;

static PalSlot pal4_slots[N_PAL4];
static PalSlot pal8_slots[N_PAL8];

static uint32_t get_pal_offset(int tp, uint16_t clut, int *color0_trans)
{
    int cx = (clut & 0x3f) << 4;
    int cy = (clut >> 6) & 0x1ff;
    uint16_t rg = clut_row_gen[cy];
    int i;

    if (tp == 0) {
        int slot = (int)((clut ^ (clut >> 10)) & (N_PAL4 - 1));
        if (pal4_slots[slot].last_used != 0 &&
            pal4_slots[slot].clut == clut &&
            pal4_slots[slot].row_gen == rg) {
            *color0_trans = pal4_slots[slot].color0_trans;
            return (uint32_t)slot * 32u;
        }
        {
            uint16_t buf[16];
            for (i = 0; i < 16; i++) buf[i] = shadow_read_u16(cx + i, cy);
            pal4_slots[slot].clut = clut;
            pal4_slots[slot].row_gen = rg;
            pal4_slots[slot].last_used = frame_num;
            pal4_slots[slot].color0_trans = (buf[0] == 0x0000) ? 1 : 0;
            vramSetBankE(VRAM_E_LCD);
            vram_copy_u16((volatile uint16_t *)(0x06880000u + (uint32_t)slot * 32u), buf, 16);
            vramSetBankE(VRAM_E_TEX_PALETTE);
            frame_pal_uploads++;
            *color0_trans = pal4_slots[slot].color0_trans;
            return (uint32_t)slot * 32u;
        }
    } else {
        int slot = (int)((clut ^ (clut >> 6)) & (N_PAL8 - 1));
        if (pal8_slots[slot].last_used != 0 &&
            pal8_slots[slot].clut == clut &&
            pal8_slots[slot].row_gen == rg) {
            *color0_trans = pal8_slots[slot].color0_trans;
            return 0x8000u + (uint32_t)slot * 512u;
        }
        {
            uint16_t buf[256];
            for (i = 0; i < 256; i++) buf[i] = shadow_read_u16(cx + i, cy);
            pal8_slots[slot].clut = clut;
            pal8_slots[slot].row_gen = rg;
            pal8_slots[slot].last_used = frame_num;
            pal8_slots[slot].color0_trans = (buf[0] == 0x0000) ? 1 : 0;
            vramSetBankE(VRAM_E_LCD);
            vram_copy_u16((volatile uint16_t *)(0x06880000u + 0x8000u + (uint32_t)slot * 512u), buf, 256);
            vramSetBankE(VRAM_E_TEX_PALETTE);
            frame_pal_uploads++;
            *color0_trans = pal8_slots[slot].color0_trans;
            return 0x8000u + (uint32_t)slot * 512u;
        }
    }
}

/* ---------------------------------------------------------------------------------------- Init */
void nds_gpu_init(void)
{
    static const int32_t proj[16] = {
        104858,       0,    0,    0,
             0, -139810,    0,    0,
             0,       0, 4096,    0,
         -4096,    4096,    0, 4096
    };

    memset(tex_slots, 0, sizeof(tex_slots));

    videoSetMode(MODE_0_3D);
    vramSetBankA(VRAM_A_TEXTURE_SLOT0);
    vramSetBankB(VRAM_B_TEXTURE_SLOT1);
    vramSetBankC(VRAM_C_TEXTURE_SLOT2);
    vramSetBankD(VRAM_D_TEXTURE_SLOT3);
    vramSetBankE(VRAM_E_TEX_PALETTE);

    glInit();
    glEnable(GL_TEXTURE_2D | GL_BLEND);
    glClearColor(0, 0, 0, 31);
    glClearPolyID(63);
    glClearDepth(0x7FFF);
    glViewport(0, 0, 255, 191);

    glMatrixMode(GL_PROJECTION);
    MATRIX_LOAD4x4 = proj[0];  MATRIX_LOAD4x4 = proj[1];  MATRIX_LOAD4x4 = proj[2];  MATRIX_LOAD4x4 = proj[3];
    MATRIX_LOAD4x4 = proj[4];  MATRIX_LOAD4x4 = proj[5];  MATRIX_LOAD4x4 = proj[6];  MATRIX_LOAD4x4 = proj[7];
    MATRIX_LOAD4x4 = proj[8];  MATRIX_LOAD4x4 = proj[9];  MATRIX_LOAD4x4 = proj[10]; MATRIX_LOAD4x4 = proj[11];
    MATRIX_LOAD4x4 = proj[12]; MATRIX_LOAD4x4 = proj[13]; MATRIX_LOAD4x4 = proj[14]; MATRIX_LOAD4x4 = proj[15];

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

/* ---------------------------------------------------------------------------------------- OT Walker */
static inline uint32_t ps1_untex_color(uint32_t rgb0)
{
    uint32_t r = (rgb0 & 0xff) >> 3;
    uint32_t g = ((rgb0 >> 8) & 0xff) >> 3;
    uint32_t b = ((rgb0 >> 16) & 0xff) >> 3;
    return RGB15(r, g, b);
}

static inline uint32_t ps1_tex_color(uint32_t rgb0, int raw_tex)
{
    uint32_t r, g, b;
    if (raw_tex) return RGB15(31, 31, 31);
    r = (rgb0 & 0xff) >> 2; if (r > 31) r = 31;
    g = ((rgb0 >> 8) & 0xff) >> 2; if (g > 31) g = 31;
    b = ((rgb0 >> 16) & 0xff) >> 2; if (b > 31) b = 31;
    return RGB15(r, g, b);
}

static inline void gx_vtx(int16_t x, int16_t y, int16_t z)
{
    GFX_VERTEX16 = ((uint32_t)(uint16_t)y << 16) | (uint16_t)x;
    GFX_VERTEX16 = (uint32_t)(uint16_t)z;
}

static inline void gx_uv(int u, int v)
{
    GFX_TEX_COORD = TEXTURE_PACK(inttot16(u), inttot16(v));
}

extern unsigned int nds_platform_vblanks(void);
extern unsigned long nds_prof_vsync_calls;
extern unsigned long nds_prof_spin_calls;
extern unsigned long nds_prof_irq_calls;
extern unsigned long nds_prof_rc2_ticks;
extern unsigned long nds_prof_vcd_sectors;
extern unsigned long nds_prof_vcd_ms;

static int      last_bound_mode = 0; /* 0=none, 1=untex, 2=tex */
static uint16_t last_bound_tpage = 0;
static uint16_t last_bound_clut = 0;
static int      last_bound_semi = 0;

static void bind_tex(uint16_t tpage, uint16_t clut, int semi, uint32_t *poly_id_ctr)
{
    int tp, abr, tx, ty, color0_trans = 0;
    uint32_t tex_off, pal_off, tex_fmt, alpha;

    if (!semi && last_bound_mode == 2 && !last_bound_semi &&
        last_bound_tpage == tpage && last_bound_clut == clut) {
        return;
    }

    tp = (tpage >> 7) & 3;
    abr = (tpage >> 5) & 3;
    tx = tpage & 0xf;
    ty = (tpage >> 4) & 1;

    if (tp > 1) tp = 1; /* fallback for unsupported 15bpp */
    if (tp == 0) frame_used_t4 |= (1u << (ty * 16 + tx));
    else         frame_used_t8 |= (1u << (ty * 16 + tx));
    tex_off = get_tex_offset(tp, tx, ty);
    pal_off = get_pal_offset(tp, clut, &color0_trans);

    tex_fmt = (tex_off >> 3)
            | (TEXTURE_SIZE_256 << 20)
            | (TEXTURE_SIZE_256 << 23)
            | ((tp == 0 ? GL_RGB16 : GL_RGB256) << 26)
            | (color0_trans ? GL_TEXTURE_COLOR0_TRANSPARENT : 0)
            | TEXGEN_TEXCOORD;

    if (semi) {
        static const uint8_t abr_alpha[4] = { 15, 20, 15, 8 };
        alpha = abr_alpha[abr];
        GFX_POLY_FORMAT = POLY_ALPHA(alpha) | POLY_ID(1 + ((*poly_id_ctr)++ % 61)) | POLY_CULL_NONE;
    } else {
        GFX_POLY_FORMAT = POLY_ALPHA(31) | POLY_ID(0) | POLY_CULL_NONE;
    }
    GFX_TEX_FORMAT = tex_fmt;
    GFX_PAL_FORMAT = pal_off >> 4;

    last_bound_mode = 2;
    last_bound_tpage = tpage;
    last_bound_clut = clut;
    last_bound_semi = semi;
}

static void bind_untex(int semi, int abr, uint32_t *poly_id_ctr)
{
    if (!semi && last_bound_mode == 1 && !last_bound_semi) {
        return;
    }
    if (semi) {
        static const uint8_t abr_alpha[4] = { 15, 20, 15, 8 };
        GFX_POLY_FORMAT = POLY_ALPHA(abr_alpha[abr & 3]) | POLY_ID(1 + ((*poly_id_ctr)++ % 61)) | POLY_CULL_NONE;
    } else {
        GFX_POLY_FORMAT = POLY_ALPHA(31) | POLY_ID(0) | POLY_CULL_NONE;
    }
    GFX_TEX_FORMAT = 0;
    last_bound_mode = 1;
    last_bound_semi = semi;
}

static inline int16_t lo16(uint32_t w) { return (int16_t)(w & 0xffff); }
static inline int16_t hi16(uint32_t w) { return (int16_t)(w >> 16); }

void nds_gpu_draw_otag(uint32_t ot_addr)
{
    uint32_t ptr = ot_addr;
    uint32_t steps = 0;
    uint32_t poly_count = 0;
    uint32_t poly_id_ctr = 0;
    uint16_t cur_tpage = 0;
    int16_t z = 3800;

    uint32_t t0 = nds_platform_ms();
    uint32_t draw_ms;

    frame_num++;
    frame_tex4_up = 0;
    frame_tex8_up = 0;
    frame_pal_uploads = 0;
    frame_dr_loads = 0;
    frame_used_t4 = 0;
    frame_used_t8 = 0;
    last_bound_mode = 0;

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    while ((ptr & 0x00ffffffu) != 0x00ffffffu && steps < 8192 && poly_count < 2000) {
        const uint32_t *w = (const uint32_t *)(0x02000000u | (ptr & 0x00ffffffu));
        uint32_t tag = w[0];
        uint32_t len = tag >> 24;
        uint32_t next = tag & 0x00ffffffu;
        steps++;

        if (len > 0) {
            uint32_t cmd = (w[1] >> 24) & 0xffu;
            uint32_t op = cmd & 0xfcu;
            int semi = (cmd & 0x02u) != 0;
            int raw_tex = (cmd & 0x01u) != 0;

            if (cmd == 0xe1u) {
                cur_tpage = (uint16_t)(w[1] & 0x9ffu);
            } else if (cmd == 0xa0u && len >= 4) {
                /* DR_LOAD inline VRAM upload */
                int lx = (int16_t)(w[2] & 0xffff);
                int ly = (int16_t)(w[2] >> 16);
                int lw = (int16_t)(w[3] & 0xffff);
                int lh = (int16_t)(w[3] >> 16);
                nds_gpu_load_image(lx, ly, lw, lh, (const uint16_t *)&w[4]);
                frame_dr_loads++;
                last_bound_mode = 0;
            } else {
                switch (op) {
                case 0x20: /* POLY_F3 */
                    bind_untex(semi, (cur_tpage >> 5) & 3, &poly_id_ctr);
                    GFX_BEGIN = GL_TRIANGLES;
                    GFX_COLOR = ps1_untex_color(w[1]);
                    gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    gx_vtx(lo16(w[3]), hi16(w[3]), z);
                    gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x28: /* POLY_F4 */
                    bind_untex(semi, (cur_tpage >> 5) & 3, &poly_id_ctr);
                    GFX_BEGIN = GL_QUADS;
                    GFX_COLOR = ps1_untex_color(w[1]);
                    gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    gx_vtx(lo16(w[3]), hi16(w[3]), z);
                    gx_vtx(lo16(w[5]), hi16(w[5]), z);
                    gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x30: /* POLY_G3 */
                    bind_untex(semi, (cur_tpage >> 5) & 3, &poly_id_ctr);
                    GFX_BEGIN = GL_TRIANGLES;
                    GFX_COLOR = ps1_untex_color(w[1]); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    GFX_COLOR = ps1_untex_color(w[3]); gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    GFX_COLOR = ps1_untex_color(w[5]); gx_vtx(lo16(w[6]), hi16(w[6]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x38: /* POLY_G4 */
                    bind_untex(semi, (cur_tpage >> 5) & 3, &poly_id_ctr);
                    GFX_BEGIN = GL_QUADS;
                    GFX_COLOR = ps1_untex_color(w[1]); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    GFX_COLOR = ps1_untex_color(w[3]); gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    GFX_COLOR = ps1_untex_color(w[7]); gx_vtx(lo16(w[8]), hi16(w[8]), z);
                    GFX_COLOR = ps1_untex_color(w[5]); gx_vtx(lo16(w[6]), hi16(w[6]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x24: /* POLY_FT3 */
                    cur_tpage = (uint16_t)(w[5] >> 16);
                    bind_tex(cur_tpage, (uint16_t)(w[3] >> 16), semi, &poly_id_ctr);
                    GFX_BEGIN = GL_TRIANGLES;
                    GFX_COLOR = ps1_tex_color(w[1], raw_tex);
                    gx_uv(w[3] & 0xff, (w[3] >> 8) & 0xff); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    gx_uv(w[5] & 0xff, (w[5] >> 8) & 0xff); gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    gx_uv(w[7] & 0xff, (w[7] >> 8) & 0xff); gx_vtx(lo16(w[6]), hi16(w[6]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x2c: /* POLY_FT4 */
                    cur_tpage = (uint16_t)(w[5] >> 16);
                    bind_tex(cur_tpage, (uint16_t)(w[3] >> 16), semi, &poly_id_ctr);
                    GFX_BEGIN = GL_QUADS;
                    GFX_COLOR = ps1_tex_color(w[1], raw_tex);
                    gx_uv(w[3] & 0xff, (w[3] >> 8) & 0xff); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    gx_uv(w[5] & 0xff, (w[5] >> 8) & 0xff); gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    gx_uv(w[9] & 0xff, (w[9] >> 8) & 0xff); gx_vtx(lo16(w[8]), hi16(w[8]), z);
                    gx_uv(w[7] & 0xff, (w[7] >> 8) & 0xff); gx_vtx(lo16(w[6]), hi16(w[6]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x34: /* POLY_GT3 */
                    cur_tpage = (uint16_t)(w[6] >> 16);
                    bind_tex(cur_tpage, (uint16_t)(w[3] >> 16), semi, &poly_id_ctr);
                    GFX_BEGIN = GL_TRIANGLES;
                    GFX_COLOR = ps1_tex_color(w[1], raw_tex); gx_uv(w[3] & 0xff, (w[3] >> 8) & 0xff); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    GFX_COLOR = ps1_tex_color(w[4], raw_tex); gx_uv(w[6] & 0xff, (w[6] >> 8) & 0xff); gx_vtx(lo16(w[5]), hi16(w[5]), z);
                    GFX_COLOR = ps1_tex_color(w[7], raw_tex); gx_uv(w[9] & 0xff, (w[9] >> 8) & 0xff); gx_vtx(lo16(w[8]), hi16(w[8]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x3c: /* POLY_GT4 */
                    cur_tpage = (uint16_t)(w[6] >> 16);
                    bind_tex(cur_tpage, (uint16_t)(w[3] >> 16), semi, &poly_id_ctr);
                    GFX_BEGIN = GL_QUADS;
                    GFX_COLOR = ps1_tex_color(w[1], raw_tex);   gx_uv(w[3] & 0xff,  (w[3] >> 8) & 0xff);  gx_vtx(lo16(w[2]),  hi16(w[2]),  z);
                    GFX_COLOR = ps1_tex_color(w[4], raw_tex);   gx_uv(w[6] & 0xff,  (w[6] >> 8) & 0xff);  gx_vtx(lo16(w[5]),  hi16(w[5]),  z);
                    GFX_COLOR = ps1_tex_color(w[10], raw_tex);  gx_uv(w[12] & 0xff, (w[12] >> 8) & 0xff); gx_vtx(lo16(w[11]), hi16(w[11]), z);
                    GFX_COLOR = ps1_tex_color(w[7], raw_tex);   gx_uv(w[9] & 0xff,  (w[9] >> 8) & 0xff);  gx_vtx(lo16(w[8]),  hi16(w[8]),  z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x60: /* TILE */
                case 0x68: /* TILE_1 */
                case 0x70: /* TILE_8 */
                case 0x78: /* TILE_16 */
                    {
                        int16_t x0 = lo16(w[2]), y0 = hi16(w[2]);
                        int16_t tw = (op == 0x60) ? lo16(w[3]) : ((op == 0x68) ? 1 : ((op == 0x70) ? 8 : 16));
                        int16_t th = (op == 0x60) ? hi16(w[3]) : tw;
                        bind_untex(semi, (cur_tpage >> 5) & 3, &poly_id_ctr);
                        GFX_BEGIN = GL_QUADS;
                        GFX_COLOR = ps1_untex_color(w[1]);
                        gx_vtx(x0,      y0,      z);
                        gx_vtx(x0 + tw, y0,      z);
                        gx_vtx(x0 + tw, y0 + th, z);
                        gx_vtx(x0,      y0 + th, z);
                        GFX_END = 0;
                        z--; poly_count++;
                    }
                    break;
                case 0x64: /* SPRT */
                case 0x74: /* SPRT_8 */
                case 0x7c: /* SPRT_16 */
                    {
                        int16_t x0 = lo16(w[2]), y0 = hi16(w[2]);
                        uint8_t u0 = w[3] & 0xff, v0 = (w[3] >> 8) & 0xff;
                        uint16_t clut = (uint16_t)(w[3] >> 16);
                        int16_t sw = (op == 0x64) ? lo16(w[4]) : ((op == 0x74) ? 8 : 16);
                        int16_t sh = (op == 0x64) ? hi16(w[4]) : sw;
                        bind_tex(cur_tpage, clut, semi, &poly_id_ctr);
                        GFX_BEGIN = GL_QUADS;
                        GFX_COLOR = ps1_tex_color(w[1], raw_tex);
                        gx_uv(u0,      v0);      gx_vtx(x0,      y0,      z);
                        gx_uv(u0 + sw, v0);      gx_vtx(x0 + sw, y0,      z);
                        gx_uv(u0 + sw, v0 + sh); gx_vtx(x0 + sw, y0 + sh, z);
                        gx_uv(u0,      v0 + sh); gx_vtx(x0,      y0 + sh, z);
                        GFX_END = 0;
                        z--; poly_count++;
                    }
                    break;
                case 0x40: /* LINE_F2 */
                    {
                        int16_t x0 = lo16(w[2]), y0 = hi16(w[2]);
                        int16_t x1 = lo16(w[3]), y1 = hi16(w[3]);
                        bind_untex(semi, (cur_tpage >> 5) & 3, &poly_id_ctr);
                        GFX_BEGIN = GL_QUADS;
                        GFX_COLOR = ps1_untex_color(w[1]);
                        gx_vtx(x0, y0,     z);
                        gx_vtx(x1, y1,     z);
                        gx_vtx(x1, y1 + 1, z);
                        gx_vtx(x0, y0 + 1, z);
                        GFX_END = 0;
                        z--; poly_count++;
                    }
                    break;
                default:
                    break;
                }
            }
        }
        ptr = next;
    }

    draw_ms = nds_platform_ms() - t0;
    {
        glFlush(0);

        if (frame_num == 1 || frame_num == 10 || frame_num == 60 ||
            frame_num == 65 || frame_num == 70 || frame_num == 80 ||
            (frame_num % 100) == 0) {
            static uint32_t last_log_ms = 0;
            static unsigned int last_vb = 0;
            uint32_t now_ms = nds_platform_ms();
            uint32_t dt = now_ms - last_log_ms;
            unsigned int vb = nds_platform_vblanks();
            unsigned int dvb = vb - last_vb;
            int u4 = __builtin_popcount(frame_used_t4);
            int u8 = __builtin_popcount(frame_used_t8);
            char buf[160];
            last_log_ms = now_ms;
            last_vb = vb;
            snprintf(buf, sizeof buf,
                     "[prof] #%lu dvb=%u p=%lu u4=%d u8=%d t4=%lu t8=%lu vcdS=%lu vcdMs=%lu liMs=%lu dt=%lums",
                     (unsigned long)frame_num, dvb, (unsigned long)poly_count, u4, u8,
                     (unsigned long)frame_tex4_up, (unsigned long)frame_tex8_up,
                     nds_prof_vcd_sectors, nds_prof_vcd_ms,
                     (unsigned long)frame_li_ms, (unsigned long)dt);
            printf("%s\n", buf);
            nds_debug_puts(buf);
            nds_prof_vsync_calls = 0;
            nds_prof_spin_calls = 0;
            nds_prof_irq_calls = 0;
            nds_prof_rc2_ticks = 0;
            nds_prof_vcd_sectors = 0;
            nds_prof_vcd_ms = 0;
            frame_li_ms = 0;
        }
    }
    (void)draw_ms;
    frame_load_images = 0;
}
