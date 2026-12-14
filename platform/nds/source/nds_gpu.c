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
/* Change counters per 32-row band of each page; a texture cache entry is stale when the
 * sum of the counters it covers differs (counters only grow, so the sum is exact). */
#define BAND_ROWS     32
#define N_BANDS       (PAGE_H / BAND_ROWS)
static uint32_t  band_gen[VRAM_NPAGES][N_BANDS];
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
                band_gen[idx][(ry & 255) / BAND_ROWS]++;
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
        /* Bump band_gen for touched destination pages */
        for (col = 0; col < w; ) {
            int rx = (dx + col) & 1023;
            int idx = (rdy >> 8) * VRAM_PAGES_X + (rx >> 6);
            int step = PAGE_W - (rx & 63);
            band_gen[idx][(rdy & 255) / BAND_ROWS]++;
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
            band_gen[idx][(ry & 255) / BAND_ROWS]++;
            col += step;
        }
    }
}

/* ---------------------------------------------------------------------------------------- 3D Texture Cache */
/* VRAM_A..D (512 KB) is one pool of 128 units of 4 KB. A PS1 texture page (256x256 texels)
 * is cached as a contiguous run of 32-row bands: a 4bpp band is 4 KB (1 unit), an 8bpp band
 * 8 KB (2 units). Only the rows a frame samples are uploaded, so a font strip or a small
 * sprite sheet costs 4 KB instead of a whole 32 KB page.
 *
 * The GX engine renders the whole display list after glFlush, so a polygon only carries a
 * VRAM offset until then. Evicting a texture or palette that an earlier polygon of the same
 * frame uses therefore corrupts that polygon. To avoid this, each frame walks the OT twice:
 * pass 1 collects the band range per page and every CLUT, allocates while pinning everything
 * the frame uses, and does all VRAM uploads in one batch; pass 2 only emits GX commands.
 */
#define TEX_UNIT      0x1000u
#define N_TEX_UNITS   128
#define N_TEX_KEYS    64        /* key = tp << 5 | ty << 4 | tx, tp 0 = 4bpp, 1 = 8bpp */
#define NO_ENTRY      0xffu

typedef struct {
    uint8_t  valid;
    uint8_t  key;
    uint8_t  blo, bhi;          /* inclusive band range */
    uint8_t  unit, nunits;
    uint32_t gensum;
    uint32_t last_used;         /* == frame_num: pinned for this frame */
} TexEntry;

static TexEntry tex_entries[N_TEX_UNITS];
static uint8_t  unit_owner[N_TEX_UNITS];
static uint8_t  key_entry[N_TEX_KEYS];
static uint8_t  need_lo[N_TEX_KEYS], need_hi[N_TEX_KEYS];
static uint8_t  need_keys[N_TEX_KEYS];
static int      n_need_keys;
static uint8_t  tex_upq[N_TEX_UNITS];
static int      n_tex_upq;

static uint32_t frame_num = 0;
static uint32_t frame_tex_up_units = 0;
static uint32_t frame_tex_units_used = 0;
static uint32_t frame_tex_overflow = 0;
static uint32_t frame_tex_repack = 0;
static uint32_t frame_pal_uploads = 0;
static uint32_t frame_pal_overflow = 0;
static uint32_t frame_dr_loads = 0;
static uint32_t frame_used_t4 = 0;
static uint32_t frame_used_t8 = 0;

static inline int key_page(int key, int second)
{
    int tx = key & 15, ty = (key >> 4) & 1;
    if (second) tx = (tx + 1) & 15;
    return ty * VRAM_PAGES_X + tx;
}

static inline int band_units(int key) { return (key >> 5) ? 2 : 1; }

static uint32_t key_gensum(int key, int blo, int bhi)
{
    uint32_t s = 0;
    int b, p1 = key_page(key, 0);
    for (b = blo; b <= bhi; b++) s += band_gen[p1][b];
    if (key >> 5) {
        int p2 = key_page(key, 1);
        for (b = blo; b <= bhi; b++) s += band_gen[p2][b];
    }
    return s;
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

static void tex_free_entry(int e)
{
    int u;
    TexEntry *t = &tex_entries[e];
    if (!t->valid) return;
    for (u = t->unit; u < t->unit + t->nunits; u++) unit_owner[u] = NO_ENTRY;
    key_entry[t->key] = NO_ENTRY;
    t->valid = 0;
}

static void tex_flush_all(void)
{
    memset(tex_entries, 0, sizeof tex_entries);
    memset(unit_owner, NO_ENTRY, sizeof unit_owner);
    memset(key_entry, NO_ENTRY, sizeof key_entry);
}

static int tex_new_entry(int key, int blo, int bhi, int unit)
{
    int e, u, n = (bhi - blo + 1) * band_units(key);
    for (e = 0; e < N_TEX_UNITS; e++) if (!tex_entries[e].valid) break;
    if (e == N_TEX_UNITS) return -1;
    tex_entries[e].valid = 1;
    tex_entries[e].key = (uint8_t)key;
    tex_entries[e].blo = (uint8_t)blo;
    tex_entries[e].bhi = (uint8_t)bhi;
    tex_entries[e].unit = (uint8_t)unit;
    tex_entries[e].nunits = (uint8_t)n;
    tex_entries[e].gensum = key_gensum(key, blo, bhi);
    tex_entries[e].last_used = frame_num;
    for (u = unit; u < unit + n; u++) unit_owner[u] = (uint8_t)e;
    key_entry[key] = (uint8_t)e;
    tex_upq[n_tex_upq++] = (uint8_t)e;
    return e;
}

/* Best run of n units that holds no entry pinned this frame; LRU by the newest owner. */
static int tex_find_run(int n)
{
    int s, u, best = -1;
    uint32_t best_score = 0xffffffffu;
    for (s = 0; s + n <= N_TEX_UNITS; s++) {
        uint32_t score = 0;
        for (u = s; u < s + n; u++) {
            uint8_t o = unit_owner[u];
            if (o != NO_ENTRY) {
                uint32_t lu = tex_entries[o].last_used;
                if (lu == frame_num) { score = 0xffffffffu; s = u; break; }
                if (lu + 1 > score) score = lu + 1;
            }
        }
        if (score < best_score) {
            best_score = score;
            best = s;
            if (score == 0) break;
        }
    }
    return best;
}

static void tex_need(uint16_t tpage, int vmin, int vmax)
{
    int tp = (tpage >> 7) & 3, key, blo, bhi;
    if (tp > 1) tp = 1; /* 15bpp is not supported; treated as 8bpp */
    key = (tp << 5) | (tpage & 0x1f);
    if (vmin < 0) vmin = 0;
    if (vmax > 255) vmax = 255;
    blo = vmin / BAND_ROWS;
    bhi = vmax / BAND_ROWS;
    if (need_hi[key] == NO_ENTRY) {
        need_keys[n_need_keys++] = (uint8_t)key;
        need_lo[key] = (uint8_t)blo;
        need_hi[key] = (uint8_t)bhi;
    } else {
        if (blo < need_lo[key]) need_lo[key] = (uint8_t)blo;
        if (bhi > need_hi[key]) need_hi[key] = (uint8_t)bhi;
    }
    if (tp == 0) frame_used_t4 |= 1u << (key & 31);
    else         frame_used_t8 |= 1u << (key & 31);
}

static void tex_allocate(void)
{
    uint8_t miss[N_TEX_KEYS], mlo[N_TEX_KEYS], mhi[N_TEX_KEYS];
    int n_miss = 0, i, j, failed = 0;

    n_tex_upq = 0;
    for (i = 0; i < n_need_keys; i++) {
        int k = need_keys[i], lo = need_lo[k], hi = need_hi[k];
        int e = key_entry[k];
        if (e != NO_ENTRY) {
            TexEntry *t = &tex_entries[e];
            if (lo >= t->blo && hi <= t->bhi) {
                uint32_t g = key_gensum(k, t->blo, t->bhi);
                t->last_used = frame_num;
                if (g != t->gensum) {
                    t->gensum = g;
                    tex_upq[n_tex_upq++] = (uint8_t)e;
                }
                continue;
            }
            /* Grow to the union so alternating ranges do not thrash. */
            if (t->blo < lo) lo = t->blo;
            if (t->bhi > hi) hi = t->bhi;
            tex_free_entry(e);
        }
        miss[n_miss] = (uint8_t)k; mlo[n_miss] = (uint8_t)lo; mhi[n_miss] = (uint8_t)hi;
        n_miss++;
    }

    /* Largest first limits fragmentation. */
    for (i = 1; i < n_miss; i++) {
        for (j = i; j > 0; j--) {
            int a = (mhi[j - 1] - mlo[j - 1] + 1) * band_units(miss[j - 1]);
            int b = (mhi[j] - mlo[j] + 1) * band_units(miss[j]);
            uint8_t t;
            if (a >= b) break;
            t = miss[j]; miss[j] = miss[j - 1]; miss[j - 1] = t;
            t = mlo[j];  mlo[j]  = mlo[j - 1];  mlo[j - 1]  = t;
            t = mhi[j];  mhi[j]  = mhi[j - 1];  mhi[j - 1]  = t;
        }
    }

    for (i = 0; i < n_miss; i++) {
        int n = (mhi[i] - mlo[i] + 1) * band_units(miss[i]);
        int s = tex_find_run(n), u;
        if (s < 0) { failed = 1; break; }
        for (u = s; u < s + n; u++) if (unit_owner[u] != NO_ENTRY) tex_free_entry(unit_owner[u]);
        tex_new_entry(miss[i], mlo[i], mhi[i], s);
    }

    if (failed) {
        /* Fragmented or over budget: repack this frame's working set from unit 0. */
        int next = 0;
        frame_tex_repack++;
        tex_flush_all();
        n_tex_upq = 0;
        n_miss = 0;
        for (i = 0; i < n_need_keys; i++) {
            int k = need_keys[i];
            miss[n_miss] = (uint8_t)k; mlo[n_miss] = need_lo[k]; mhi[n_miss] = need_hi[k];
            n_miss++;
        }
        for (i = 1; i < n_miss; i++) {
            for (j = i; j > 0; j--) {
                int a = (mhi[j - 1] - mlo[j - 1] + 1) * band_units(miss[j - 1]);
                int b = (mhi[j] - mlo[j] + 1) * band_units(miss[j]);
                uint8_t t;
                if (a >= b) break;
                t = miss[j]; miss[j] = miss[j - 1]; miss[j - 1] = t;
                t = mlo[j];  mlo[j]  = mlo[j - 1];  mlo[j - 1]  = t;
                t = mhi[j];  mhi[j]  = mhi[j - 1];  mhi[j - 1]  = t;
            }
        }
        for (i = 0; i < n_miss; i++) {
            int n = (mhi[i] - mlo[i] + 1) * band_units(miss[i]);
            if (next + n > N_TEX_UNITS) { frame_tex_overflow++; continue; }
            tex_new_entry(miss[i], mlo[i], mhi[i], next);
            next += n;
        }
    }

    frame_tex_units_used = 0;
    for (i = 0; i < n_need_keys; i++) {
        int e = key_entry[need_keys[i]];
        if (e != NO_ENTRY) frame_tex_units_used += tex_entries[e].nunits;
    }
}

static void tex_upload_entry(int e)
{
    const TexEntry *t = &tex_entries[e];
    volatile uint16_t *dst = (volatile uint16_t *)(0x06800000u + (uint32_t)t->unit * TEX_UNIT);
    int r0 = t->blo * BAND_ROWS;
    int nrows = (t->bhi - t->blo + 1) * BAND_ROWS;
    const uint16_t *p1 = vram_pages[key_page(t->key, 0)];

    if ((t->key >> 5) == 0) {
        if (p1) vram_copy_u16(dst, p1 + r0 * PAGE_W, nrows * PAGE_W);
        else    vram_zero_u16(dst, nrows * PAGE_W);
    } else {
        const uint16_t *p2 = vram_pages[key_page(t->key, 1)];
        int r;
        for (r = r0; r < r0 + nrows; r++) {
            if (p1) vram_copy_u16(dst, p1 + r * PAGE_W, PAGE_W);
            else    vram_zero_u16(dst, PAGE_W);
            dst += PAGE_W;
            if (p2) vram_copy_u16(dst, p2 + r * PAGE_W, PAGE_W);
            else    vram_zero_u16(dst, PAGE_W);
            dst += PAGE_W;
        }
    }
    frame_tex_up_units += t->nunits;
}

/* ---------------------------------------------------------------------------------------- 3D Palette Cache */
/* VRAM_E = 64 KB (0x06880000):
 *   4bpp CLUTs: 256 sets x 4 ways x 32 B = 32 KB (0x0000..0x7FFF)
 *   8bpp CLUTs: 64 x 512 B, fully associative   = 32 KB (0x8000..0xFFFF)
 * Slots used this frame are never replaced within the frame.
 */
#define PAL4_SETS 256
#define PAL4_WAYS 4
#define N_PAL4    (PAL4_SETS * PAL4_WAYS)
#define N_PAL8    64

typedef struct {
    uint16_t clut;
    uint16_t row_gen;
    uint32_t last_used;
    uint8_t  valid;
    uint8_t  color0_trans;
} PalSlot;

static PalSlot  pal4_slots[N_PAL4];
static PalSlot  pal8_slots[N_PAL8];
static uint16_t pal_upq[N_PAL4 + N_PAL8]; /* slot index; 8bpp slots are N_PAL4 + i */
static int      n_pal_upq;

static inline int pal4_set(uint16_t clut)
{
    return (int)((((uint32_t)clut * 40503u) >> 8) & (PAL4_SETS - 1));
}

static int pal_find(int tp, uint16_t clut)
{
    int i;
    if (tp == 0) {
        int base = pal4_set(clut) * PAL4_WAYS;
        for (i = base; i < base + PAL4_WAYS; i++)
            if (pal4_slots[i].valid && pal4_slots[i].clut == clut) return i;
    } else {
        for (i = 0; i < N_PAL8; i++)
            if (pal8_slots[i].valid && pal8_slots[i].clut == clut) return N_PAL4 + i;
    }
    return -1;
}

static void pal_need(uint16_t tpage, uint16_t clut)
{
    int tp = (tpage >> 7) & 3, idx, i, lo, n;
    PalSlot *slots, *ps;
    uint16_t rg = clut_row_gen[(clut >> 6) & 0x1ff];
    if (tp > 1) tp = 1;

    idx = pal_find(tp, clut);
    if (idx >= 0) {
        ps = (idx < N_PAL4) ? &pal4_slots[idx] : &pal8_slots[idx - N_PAL4];
        if (ps->last_used == frame_num) return;
        ps->last_used = frame_num;
        if (ps->row_gen != rg) {
            ps->row_gen = rg;
            pal_upq[n_pal_upq++] = (uint16_t)idx;
        }
        return;
    }

    if (tp == 0) { slots = pal4_slots; lo = pal4_set(clut) * PAL4_WAYS; n = PAL4_WAYS; }
    else         { slots = pal8_slots; lo = 0; n = N_PAL8; }
    {
        int best = -1;
        uint32_t best_lu = 0xffffffffu;
        for (i = lo; i < lo + n; i++) {
            uint32_t lu = slots[i].valid ? slots[i].last_used + 1 : 0;
            if (slots[i].valid && slots[i].last_used == frame_num) continue;
            if (lu < best_lu) { best_lu = lu; best = i; }
        }
        if (best < 0) {
            /* Every candidate is in use this frame: overwrite one and count it. */
            frame_pal_overflow++;
            best = lo;
        }
        ps = &slots[best];
        ps->valid = 1;
        ps->clut = clut;
        ps->row_gen = rg;
        ps->last_used = frame_num;
        idx = (tp == 0) ? best : N_PAL4 + best;
        pal_upq[n_pal_upq++] = (uint16_t)idx;
    }
}

static void pal_upload(int idx)
{
    int tp = idx >= N_PAL4;
    PalSlot *ps = tp ? &pal8_slots[idx - N_PAL4] : &pal4_slots[idx];
    int cx = (ps->clut & 0x3f) << 4;
    int cy = (ps->clut >> 6) & 0x1ff;
    int n = tp ? 256 : 16, i;
    uint16_t buf[256];
    uint32_t off = tp ? 0x8000u + (uint32_t)(idx - N_PAL4) * 512u : (uint32_t)idx * 32u;
    for (i = 0; i < n; i++) buf[i] = shadow_read_u16(cx + i, cy);
    ps->color0_trans = (buf[0] == 0x0000) ? 1 : 0;
    vram_copy_u16((volatile uint16_t *)(0x06880000u + off), buf, n);
    frame_pal_uploads++;
}

/* One LCD window per frame for every texture and palette upload. */
static void vram_commit(void)
{
    int i;
    if (n_tex_upq) {
        vramSetBankA(VRAM_A_LCD);
        vramSetBankB(VRAM_B_LCD);
        vramSetBankC(VRAM_C_LCD);
        vramSetBankD(VRAM_D_LCD);
        for (i = 0; i < n_tex_upq; i++) tex_upload_entry(tex_upq[i]);
        vramSetBankA(VRAM_A_TEXTURE_SLOT0);
        vramSetBankB(VRAM_B_TEXTURE_SLOT1);
        vramSetBankC(VRAM_C_TEXTURE_SLOT2);
        vramSetBankD(VRAM_D_TEXTURE_SLOT3);
    }
    if (n_pal_upq) {
        vramSetBankE(VRAM_E_LCD);
        for (i = 0; i < n_pal_upq; i++) pal_upload(pal_upq[i]);
        vramSetBankE(VRAM_E_TEX_PALETTE);
    }
    n_tex_upq = 0;
    n_pal_upq = 0;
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

    tex_flush_all();
    memset(need_hi, NO_ENTRY, sizeof need_hi);
    memset(pal4_slots, 0, sizeof pal4_slots);
    memset(pal8_slots, 0, sizeof pal8_slots);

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
static int      cur_vbase = 0;       /* first texel row of the bound texture run */

/* Returns 0 when the page or CLUT has no VRAM this frame; the caller skips the primitive. */
static int bind_tex(uint16_t tpage, uint16_t clut, int semi, uint32_t *poly_id_ctr)
{
    int tp, abr, key, e, pidx, color0_trans;
    uint32_t tex_off, pal_off, tex_fmt;
    const TexEntry *t;

    if (!semi && last_bound_mode == 2 && !last_bound_semi &&
        last_bound_tpage == tpage && last_bound_clut == clut) {
        return 1;
    }

    tp = (tpage >> 7) & 3;
    abr = (tpage >> 5) & 3;
    if (tp > 1) tp = 1; /* 15bpp is not supported; treated as 8bpp */
    key = (tp << 5) | (tpage & 0x1f);
    e = key_entry[key];
    if (e == NO_ENTRY || tex_entries[e].last_used != frame_num) { last_bound_mode = 0; return 0; }
    pidx = pal_find(tp, clut);
    if (pidx < 0) { last_bound_mode = 0; return 0; }

    t = &tex_entries[e];
    tex_off = (uint32_t)t->unit * TEX_UNIT;
    cur_vbase = t->blo * BAND_ROWS;
    if (tp == 0) {
        pal_off = (uint32_t)pidx * 32u;
        color0_trans = pal4_slots[pidx].color0_trans;
    } else {
        pal_off = 0x8000u + (uint32_t)(pidx - N_PAL4) * 512u;
        color0_trans = pal8_slots[pidx - N_PAL4].color0_trans;
    }

    tex_fmt = (tex_off >> 3)
            | (TEXTURE_SIZE_256 << 20)
            | (TEXTURE_SIZE_256 << 23)
            | ((tp == 0 ? GL_RGB16 : GL_RGB256) << 26)
            | (color0_trans ? GL_TEXTURE_COLOR0_TRANSPARENT : 0)
            | TEXGEN_TEXCOORD;

    if (semi) {
        static const uint8_t abr_alpha[4] = { 15, 20, 15, 8 };
        GFX_POLY_FORMAT = POLY_ALPHA(abr_alpha[abr]) | POLY_ID(1 + ((*poly_id_ctr)++ % 61)) | POLY_CULL_NONE;
    } else {
        GFX_POLY_FORMAT = POLY_ALPHA(31) | POLY_ID(0) | POLY_CULL_NONE;
    }
    GFX_TEX_FORMAT = tex_fmt;
    GFX_PAL_FORMAT = pal_off >> 4;

    last_bound_mode = 2;
    last_bound_tpage = tpage;
    last_bound_clut = clut;
    last_bound_semi = semi;
    return 1;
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
static inline int uv_v(uint32_t w) { return (int)((w >> 8) & 0xff); }

/* Texel coordinate relative to the bound band run. */
#define UV(word) gx_uv((int)((word) & 0xff), uv_v(word) - cur_vbase)

#define OT_STEP_CAP  8192
#define OT_POLY_CAP  2000

static inline const uint32_t *ot_words(uint32_t ptr)
{
    return (const uint32_t *)(0x02000000u | (ptr & 0x00ffffffu));
}

/* Pass 1: apply inline VRAM loads, then record every texture band range and CLUT the
 * frame samples. Mirrors the texpage tracking of pass 2. */
static void ot_collect(uint32_t ot_addr)
{
    uint32_t ptr = ot_addr, steps = 0;
    uint16_t cur_tpage = 0;

    while ((ptr & 0x00ffffffu) != 0x00ffffffu && steps < OT_STEP_CAP) {
        const uint32_t *w = ot_words(ptr);
        uint32_t tag = w[0];
        uint32_t len = tag >> 24;
        steps++;
        if (len > 0) {
            uint32_t cmd = (w[1] >> 24) & 0xffu;
            uint32_t op = cmd & 0xfcu;
            uint16_t tpage = 0, clut = 0;
            int vmin = 256, vmax = -1, textured = 1;

            if (cmd == 0xe1u) {
                cur_tpage = (uint16_t)(w[1] & 0x9ffu);
                textured = 0;
            } else if (cmd == 0xa0u && len >= 4) {
                int lx = (int16_t)(w[2] & 0xffff);
                int ly = (int16_t)(w[2] >> 16);
                int lw = (int16_t)(w[3] & 0xffff);
                int lh = (int16_t)(w[3] >> 16);
                nds_gpu_load_image(lx, ly, lw, lh, (const uint16_t *)&w[4]);
                frame_dr_loads++;
                textured = 0;
            } else {
#define VV(word) do { int v_ = uv_v(word); if (v_ < vmin) vmin = v_; if (v_ > vmax) vmax = v_; } while (0)
                switch (op) {
                case 0x24: /* POLY_FT3 */
                    cur_tpage = tpage = (uint16_t)(w[5] >> 16); clut = (uint16_t)(w[3] >> 16);
                    VV(w[3]); VV(w[5]); VV(w[7]);
                    break;
                case 0x2c: /* POLY_FT4 */
                    cur_tpage = tpage = (uint16_t)(w[5] >> 16); clut = (uint16_t)(w[3] >> 16);
                    VV(w[3]); VV(w[5]); VV(w[7]); VV(w[9]);
                    break;
                case 0x34: /* POLY_GT3 */
                    cur_tpage = tpage = (uint16_t)(w[6] >> 16); clut = (uint16_t)(w[3] >> 16);
                    VV(w[3]); VV(w[6]); VV(w[9]);
                    break;
                case 0x3c: /* POLY_GT4 */
                    cur_tpage = tpage = (uint16_t)(w[6] >> 16); clut = (uint16_t)(w[3] >> 16);
                    VV(w[3]); VV(w[6]); VV(w[9]); VV(w[12]);
                    break;
                case 0x64: /* SPRT */
                case 0x74: /* SPRT_8 */
                case 0x7c: /* SPRT_16 */
                    {
                        int sh = (op == 0x64) ? hi16(w[4]) : ((op == 0x74) ? 8 : 16);
                        tpage = cur_tpage; clut = (uint16_t)(w[3] >> 16);
                        vmin = uv_v(w[3]);
                        vmax = vmin + (sh > 0 ? sh - 1 : 0);
                        if (vmax > 255) { vmin = 0; vmax = 255; } /* PS1 wraps v */
                    }
                    break;
                default:
                    textured = 0;
                    break;
                }
#undef VV
            }
            if (textured) {
                tex_need(tpage, vmin, vmax);
                pal_need(tpage, clut);
            }
        }
        ptr = tag & 0x00ffffffu;
    }
}

void nds_gpu_draw_otag(uint32_t ot_addr)
{
    uint32_t ptr = ot_addr;
    uint32_t steps = 0;
    uint32_t poly_count = 0;
    uint32_t poly_id_ctr = 0;
    uint16_t cur_tpage = 0;
    int16_t z = 3800;
    int i;

    frame_num++;
    frame_tex_up_units = 0;
    frame_tex_overflow = 0;
    frame_tex_repack = 0;
    frame_pal_uploads = 0;
    frame_pal_overflow = 0;
    frame_dr_loads = 0;
    frame_used_t4 = 0;
    frame_used_t8 = 0;
    last_bound_mode = 0;

    /* Pass 1: working set, allocation and all VRAM uploads. */
    n_need_keys = 0;
    n_pal_upq = 0;
    ot_collect(ot_addr);
    tex_allocate();
    vram_commit();
    for (i = 0; i < n_need_keys; i++) need_hi[need_keys[i]] = NO_ENTRY;

    /* Pass 2: GX commands only. */
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    while ((ptr & 0x00ffffffu) != 0x00ffffffu && steps < OT_STEP_CAP && poly_count < OT_POLY_CAP) {
        const uint32_t *w = ot_words(ptr);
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
                /* DR_LOAD was applied in pass 1. */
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
                    if (!bind_tex(cur_tpage, (uint16_t)(w[3] >> 16), semi, &poly_id_ctr)) break;
                    GFX_BEGIN = GL_TRIANGLES;
                    GFX_COLOR = ps1_tex_color(w[1], raw_tex);
                    UV(w[3]); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    UV(w[5]); gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    UV(w[7]); gx_vtx(lo16(w[6]), hi16(w[6]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x2c: /* POLY_FT4 */
                    cur_tpage = (uint16_t)(w[5] >> 16);
                    if (!bind_tex(cur_tpage, (uint16_t)(w[3] >> 16), semi, &poly_id_ctr)) break;
                    GFX_BEGIN = GL_QUADS;
                    GFX_COLOR = ps1_tex_color(w[1], raw_tex);
                    UV(w[3]); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    UV(w[5]); gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    UV(w[9]); gx_vtx(lo16(w[8]), hi16(w[8]), z);
                    UV(w[7]); gx_vtx(lo16(w[6]), hi16(w[6]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x34: /* POLY_GT3 */
                    cur_tpage = (uint16_t)(w[6] >> 16);
                    if (!bind_tex(cur_tpage, (uint16_t)(w[3] >> 16), semi, &poly_id_ctr)) break;
                    GFX_BEGIN = GL_TRIANGLES;
                    GFX_COLOR = ps1_tex_color(w[1], raw_tex); UV(w[3]); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    GFX_COLOR = ps1_tex_color(w[4], raw_tex); UV(w[6]); gx_vtx(lo16(w[5]), hi16(w[5]), z);
                    GFX_COLOR = ps1_tex_color(w[7], raw_tex); UV(w[9]); gx_vtx(lo16(w[8]), hi16(w[8]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x3c: /* POLY_GT4 */
                    cur_tpage = (uint16_t)(w[6] >> 16);
                    if (!bind_tex(cur_tpage, (uint16_t)(w[3] >> 16), semi, &poly_id_ctr)) break;
                    GFX_BEGIN = GL_QUADS;
                    GFX_COLOR = ps1_tex_color(w[1], raw_tex);  UV(w[3]);  gx_vtx(lo16(w[2]),  hi16(w[2]),  z);
                    GFX_COLOR = ps1_tex_color(w[4], raw_tex);  UV(w[6]);  gx_vtx(lo16(w[5]),  hi16(w[5]),  z);
                    GFX_COLOR = ps1_tex_color(w[10], raw_tex); UV(w[12]); gx_vtx(lo16(w[11]), hi16(w[11]), z);
                    GFX_COLOR = ps1_tex_color(w[7], raw_tex);  UV(w[9]);  gx_vtx(lo16(w[8]),  hi16(w[8]),  z);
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
                        int u0 = (int)(w[3] & 0xff), v0 = uv_v(w[3]);
                        uint16_t clut = (uint16_t)(w[3] >> 16);
                        int16_t sw = (op == 0x64) ? lo16(w[4]) : ((op == 0x74) ? 8 : 16);
                        int16_t sh = (op == 0x64) ? hi16(w[4]) : sw;
                        if (!bind_tex(cur_tpage, clut, semi, &poly_id_ctr)) break;
                        if (v0 + sh > 256) v0 = 0; /* matches the full-page band range of pass 1 */
                        v0 -= cur_vbase;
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

    glFlush(0);

    if (frame_num == 1 || frame_num == 10 || frame_num == 60 ||
        frame_num == 65 || frame_num == 70 || frame_num == 80 ||
        (frame_num % 100) == 0 || frame_tex_overflow || frame_pal_overflow) {
        static uint32_t last_log_ms = 0;
        static unsigned int last_vb = 0;
        static unsigned int ovf_logs = 0;
        uint32_t now_ms = nds_platform_ms();
        uint32_t dt = now_ms - last_log_ms;
        unsigned int vb = nds_platform_vblanks();
        unsigned int dvb = vb - last_vb;
        int u4 = __builtin_popcount(frame_used_t4);
        int u8 = __builtin_popcount(frame_used_t8);
        char buf[192];
        int is_ovf = (frame_tex_overflow || frame_pal_overflow);
        if (!is_ovf || ovf_logs < 20) {
            if (is_ovf) ovf_logs++;
            last_log_ms = now_ms;
            last_vb = vb;
            snprintf(buf, sizeof buf,
                     "[prof] #%lu dvb=%u p=%lu u4=%d u8=%d tu=%lu/%d tup=%lu rp=%lu tov=%lu pup=%lu pov=%lu dr=%lu vcdS=%lu vcdMs=%lu liMs=%lu dt=%lums",
                     (unsigned long)frame_num, dvb, (unsigned long)poly_count, u4, u8,
                     (unsigned long)frame_tex_units_used, N_TEX_UNITS,
                     (unsigned long)frame_tex_up_units, (unsigned long)frame_tex_repack,
                     (unsigned long)frame_tex_overflow,
                     (unsigned long)frame_pal_uploads, (unsigned long)frame_pal_overflow,
                     (unsigned long)frame_dr_loads,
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
    frame_load_images = 0;
}
