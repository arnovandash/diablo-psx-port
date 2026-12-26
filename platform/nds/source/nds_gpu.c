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

/* Gamma (Enhancements menu): applied to 5-bit colour channels where colours reach the DS, i.e.
 * palettes on upload, untextured vertex colours and the baked additive texels. out =
 * 31 * (in / 31) ^ (1 / g), as the browser build's filter does. */
static const uint8_t gamma_tables[6][32] = {
    {0, 0, 1, 1, 2, 2, 3, 4, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 17, 18, 19, 20, 22, 23, 24, 25, 27, 28, 30, 31},
    {0, 1, 1, 2, 3, 4, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 19, 20, 21, 22, 23, 24, 25, 26, 28, 29, 30, 31},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31},
    {0, 2, 3, 4, 5, 6, 7, 8, 10, 11, 12, 13, 14, 15, 16, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 27, 28, 29, 30, 31},
    {0, 2, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 20, 21, 22, 23, 24, 25, 25, 26, 27, 28, 29, 29, 30, 31},
    {0, 3, 5, 7, 8, 9, 10, 11, 13, 14, 15, 16, 16, 17, 18, 19, 20, 21, 22, 22, 23, 24, 25, 25, 26, 27, 28, 28, 29, 30, 30, 31},
};
static const uint8_t *gam = gamma_tables[2];
static int gam_on = 0;

static inline uint16_t gam15(uint16_t c)
{
    if (!gam_on) return c;
    return (uint16_t)((c & 0x8000) | gam[c & 31] | (gam[(c >> 5) & 31] << 5) | (gam[(c >> 10) & 31] << 10));
}

/* step: index into the settings gamma values (2 = 1.0). Palettes re-upload on their next use. */
void nds_gpu_set_gamma(int step)
{
    int i;
    if (step < 0 || step > 5) step = 2;
    if (gam == gamma_tables[step]) return;
    gam = gamma_tables[step];
    gam_on = step != 2;
    for (i = 0; i < 512; i++) clut_row_gen[i]++;
}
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
    uint16_t *pg = vram_pages[idx];
    /* A missing page reads as zero: writing zero there needs no memory. Boot and FMV clear
     * whole 320x256 areas to black; allocating pages for that alone starved the heap, and the
     * last page loaded (31, tpage 0x1f: the town ground tips) then failed to allocate. */
    if (!pg) {
        if (val == 0) return;
        pg = get_or_alloc_page(idx);
        if (!pg) return;
    }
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

void nds_gpu_store_image(int x, int y, int w, int h, uint16_t *dst)
{
    int row, col;
    if (!dst || w <= 0 || h <= 0) return;
    for (row = 0; row < h; row++)
        for (col = 0; col < w; col++)
            *dst++ = shadow_read_u16(x + col, y + row);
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
/* Rect cache. Every textured primitive samples one axis-aligned uv rectangle of its PS1
 * texture page. Each unique rectangle is cached as its own DS texture: width rounded up to a
 * power of two (it is the row stride), height exactly the rows used. A town frame needs
 * about 160 KB this way, against 500+ KB for whole pages or row bands, because the game
 * packs sprites all over its pages and a frame only samples part of each.
 *
 * VRAM_A..D (512 KB) is 2048 units of 256 bytes, filled by a ring allocator. The GX engine
 * renders the whole display list after glFlush, so a polygon only carries a VRAM offset until
 * then: evicting a texture an earlier polygon of the same frame uses would corrupt it. Each
 * frame therefore walks the OT twice. Pass 1 looks up or allocates every rectangle and pins
 * it for the frame (the ring skips pinned entries); pass 2 only emits GX commands. Uploads
 * are queued and written at the next VBlank after glFlush (see vram_commit).
 */
#define RECT_UNIT     256u
#define N_RUNITS      2048
#define N_RECTS       512
#define RECT_BUCKETS  512
#define NO_RECT       0xffffu

typedef struct {
    uint32_t rk;          /* key << 24 | (u0 >> 3) << 19 | vmin << 11 | log2(W/8) << 8 | (h - 1) */
    uint32_t gensum;
    uint32_t last_used;   /* == frame_num: pinned for this frame */
    uint16_t unit, nunits;
    uint16_t next;        /* bucket chain */
    uint16_t clut;        /* additive variants (RK_ADD) only: the CLUT baked into the texels */
    uint8_t  valid;
} RectEntry;

/* PS1 additive blending (ABR 1: torches, falling gold, menu glow) has no DS equivalent. It is
 * approximated per texel: alpha = brightness (max channel), colour = the same hue at full
 * brightness, so dst*(1-a) + C*a ~= dst + src. Black adds nothing and vanishes. Such
 * primitives sample an A5I3 (or A3I5, NDS_ADD_FMT) copy of their rect with the CLUT baked in
 * (RK_ADD set in rk). Gouraud quads are split into a grid (draw_gt4_add). */
#define RK_ADD (1u << 30)
/* Semi primitive whose 4bpp palette mixes STP and non-STP colours (the target highlight: the
 * game copies the palette and sets STP only on the outline colour). The PS1 blends only the
 * STP texels; the DS gets that per texel from an A3I5 copy of the rect: index = the 4bpp index
 * into the CLUT's own palette slot, alpha = 7 for plain texels, MIX_STP_ALPHA for STP ones. */
#define RK_MIX (1u << 31)
#define RK_BAKED (RK_ADD | RK_MIX)   /* texels depend on the CLUT: it is part of the key */
#define MIX_STP_ALPHA 4
#define N_PAL8_ALL 64

typedef struct {
    uint16_t tpage, clut;
    int umin, umax, vmin, vmax;
} PrimTex;

static RectEntry rects[N_RECTS];
static uint16_t  rect_bucket[RECT_BUCKETS];
static uint16_t  runit_owner[N_RUNITS];
static int       ring_head = 0;
static int       rect_cursor = 0;
static int       rect_failed = 0;
static uint16_t  tex_upq[N_RECTS];
static int32_t   tex_upq_stage[N_RECTS];  /* byte offset of the snapshot in stage_buf, -1 = none */
static int       n_tex_upq;

/* Uploads go out from the VBlank IRQ, but the game keeps loading into its VRAM (the player's
 * next animation frame, for one) in between. Data is therefore snapshotted here when it is
 * queued, so the IRQ never reads a half-written shadow. Overflow falls back to reading the
 * shadow in the IRQ (scene changes only). */
#define STAGE_BYTES (32 * 1024)
static uint32_t stage_buf[STAGE_BYTES / 4];
static uint32_t stage_used = 0;
static uint32_t queue_bytes = 0;   /* bytes queued for upload this frame */

static uint32_t frame_num = 0;
static uint32_t frame_tex_up_bytes = 0;
static uint32_t frame_tex_bytes_used = 0;
static uint32_t frame_tex_rects = 0;
static uint32_t frame_tex_overflow = 0;
static uint32_t frame_tex_repack = 0;
static uint32_t frame_pal_uploads = 0;
static uint32_t frame_pal_overflow = 0;
static uint32_t frame_dr_loads = 0;
static uint32_t frame_used_t4 = 0;
static uint32_t frame_used_t8 = 0;
static uint32_t frame_cow = 0;

/* An entry is in use when this frame, the previous one or the one before it samples it: the
 * frame on screen (re-rendered every refresh until the next swap) is one of the last two, since
 * pass 1 of a new frame does not wait for the previous swap. In use entries are never written. */
#define IN_USE(lu) ((uint32_t)(lu) + 2u >= frame_num)
#define ON_SCREEN(lu) ((lu) != frame_num && IN_USE(lu))

static inline int key_page(int key, int second)
{
    int tx = key & 15, ty = (key >> 4) & 1;
    if (second) tx = (tx + 1) & 15;
    return ty * VRAM_PAGES_X + tx;
}

ITCM_CODE static uint32_t key_gensum(int key, int blo, int bhi)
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

static inline int rk_key(uint32_t rk)  { return (int)((rk >> 24) & 63); }
static inline int rk_u0(uint32_t rk)   { return (int)(((rk >> 19) & 31) << 3); }
static inline int rk_vmin(uint32_t rk) { return (int)((rk >> 11) & 255); }
static inline int rk_wlog(uint32_t rk) { return (int)((rk >> 8) & 7); }   /* W = 8 << wlog */
static inline int rk_h(uint32_t rk)    { return (int)(rk & 255) + 1; }

static inline uint32_t rk_bytes(uint32_t rk)
{
    uint32_t texels = (8u << rk_wlog(rk)) * (uint32_t)rk_h(rk);
    return ((rk & RK_BAKED) || (rk_key(rk) >> 5)) ? texels : texels >> 1;
}

static inline int rk_hash(uint32_t rk, uint16_t clut)
{
    if (rk & RK_BAKED) rk ^= (uint32_t)clut * 0x9e3779b1u;
    return (int)((rk * 2654435761u) >> 23) & (RECT_BUCKETS - 1);
}

/* Rectangle key for a primitive's uv bounds; 0xffffffff when not textured. */
ITCM_CODE static uint32_t prim_rect_key(const PrimTex *t)
{
    int tp = (t->tpage >> 7) & 3, key, u0, wpx, wlog = 0, h;
    if (tp > 1) tp = 1; /* 15bpp is not supported; treated as 8bpp */
    key = (tp << 5) | (t->tpage & 0x1f);
    u0 = t->umin & ~7;
    wpx = t->umax - u0 + 1;
    while ((8 << wlog) < wpx && wlog < 5) wlog++;
    h = t->vmax - t->vmin + 1;
    return ((uint32_t)key << 24) | ((uint32_t)(u0 >> 3) << 19) | ((uint32_t)t->vmin << 11) |
           ((uint32_t)wlog << 8) | (uint32_t)(h - 1);
}

ITCM_CODE static int rect_lookup(uint32_t rk, uint16_t clut)
{
    uint16_t e = rect_bucket[rk_hash(rk, clut)];
    if (!(rk & RK_BAKED)) clut = 0;
    while (e != NO_RECT) {
        if (rects[e].rk == rk && rects[e].clut == clut) return e;
        e = rects[e].next;
    }
    return -1;
}

ITCM_CODE static void rect_remove(int e)
{
    RectEntry *r = &rects[e];
    uint16_t *pp;
    int u;
    if (!r->valid) return;
    pp = &rect_bucket[rk_hash(r->rk, r->clut)];
    while (*pp != NO_RECT && *pp != (uint16_t)e) pp = &rects[*pp].next;
    if (*pp == (uint16_t)e) *pp = r->next;
    for (u = r->unit; u < r->unit + r->nunits; u++)
        if (runit_owner[u] == (uint16_t)e) runit_owner[u] = NO_RECT;
    r->valid = 0;
}

/* Drops an entry from lookup but keeps its VRAM owned until it ages out of IN_USE. */
ITCM_CODE static void rect_unlink(int e)
{
    uint16_t *pp = &rect_bucket[rk_hash(rects[e].rk, rects[e].clut)];
    while (*pp != NO_RECT && *pp != (uint16_t)e) pp = &rects[*pp].next;
    if (*pp == (uint16_t)e) *pp = rects[e].next;
    rects[e].next = NO_RECT;
}

static void tex_flush_all(void)
{
    memset(rects, 0, sizeof rects);
    memset(rect_bucket, 0xff, sizeof rect_bucket);
    memset(runit_owner, 0xff, sizeof runit_owner);
    ring_head = 0;
    rect_cursor = 0;
    n_tex_upq = 0;
}

/* Ring allocation of n units, skipping entries pinned this frame. */
ITCM_CODE static int ring_alloc(int n)
{
    int scanned = 0;
    while (scanned < 2 * N_RUNITS) {
        int u, blocked = -1;
        if (ring_head + n > N_RUNITS) {
            scanned += N_RUNITS - ring_head;
            ring_head = 0;
            continue;
        }
        for (u = ring_head; u < ring_head + n; u++) {
            uint16_t o = runit_owner[u];
            if (o != NO_RECT && IN_USE(rects[o].last_used)) {
                blocked = rects[o].unit + rects[o].nunits;
                break;
            }
        }
        if (blocked < 0) {
            int s = ring_head;
            for (u = s; u < s + n; u++)
                if (runit_owner[u] != NO_RECT) rect_remove(runit_owner[u]);
            ring_head += n;
            return s;
        }
        scanned += blocked - ring_head;
        ring_head = blocked;
    }
    return -1;
}

ITCM_CODE static int rect_new_entry(void)
{
    int i;
    for (i = 0; i < N_RECTS; i++) {
        int e = (rect_cursor + i) & (N_RECTS - 1);
        if (!rects[e].valid) { rect_cursor = (e + 1) & (N_RECTS - 1); return e; }
    }
    for (i = 0; i < N_RECTS; i++) {
        int e = (rect_cursor + i) & (N_RECTS - 1);
        if (!IN_USE(rects[e].last_used)) {
            rect_remove(e);
            rect_cursor = (e + 1) & (N_RECTS - 1);
            return e;
        }
    }
    return -1;
}

static void tex_fill(volatile uint16_t *dst, uint32_t rk, uint16_t clut, int r0, int r1);

ITCM_CODE static void tex_queue(int e)
{
    uint32_t bytes;
    if (n_tex_upq >= N_RECTS) return;
    bytes = rk_bytes(rects[e].rk);
    queue_bytes += bytes;
    tex_upq[n_tex_upq] = (uint16_t)e;
    tex_upq_stage[n_tex_upq] = -1;
    if (stage_used + bytes <= STAGE_BYTES) {
        tex_fill((volatile uint16_t *)((uint8_t *)stage_buf + stage_used), rects[e].rk, rects[e].clut, 0, rk_h(rects[e].rk));
        tex_upq_stage[n_tex_upq] = (int32_t)stage_used;
        stage_used += (bytes + 3u) & ~3u;
    }
    n_tex_upq++;
}

/* Pass 1: pin or allocate the rectangle a primitive samples. */
/* variant: 0 plain, 1 additive (RK_ADD), 2 mixed STP (RK_MIX) */
ITCM_CODE static int tex_need(const PrimTex *t, int variant)
{
    int add = variant != 0;
    uint32_t rk = prim_rect_key(t) | (variant == 1 ? RK_ADD : variant == 2 ? RK_MIX : 0);
    uint16_t clut = add ? t->clut : 0;
    int key = rk_key(rk), e, n, s;
    uint32_t gs = key_gensum(key, t->vmin / BAND_ROWS, t->vmax / BAND_ROWS);
    if (add) gs += (uint32_t)clut_row_gen[(clut >> 6) & 0x1ff] << 20; /* baked CLUT changed */

    if (key >> 5) frame_used_t8 |= 1u << (key & 31);
    else          frame_used_t4 |= 1u << (key & 31);

    e = rect_lookup(rk, clut);
    if (e >= 0 && rects[e].gensum != gs && ON_SCREEN(rects[e].last_used)) {
        /* Changed, and the frame on screen still samples the old texels: copy on write. */
        frame_cow++;
        rect_unlink(e);
        e = -1;
    }
    if (e >= 0) {
        RectEntry *r = &rects[e];
        if (r->last_used != frame_num) {
            r->last_used = frame_num;
            frame_tex_rects++;
            frame_tex_bytes_used += rk_bytes(rk);
        }
        if (r->gensum != gs) {
            r->gensum = gs;
            tex_queue(e);
        }
        return e;
    }

    n = (int)((rk_bytes(rk) + RECT_UNIT - 1) / RECT_UNIT);
    s = ring_alloc(n);
    if (s < 0) { rect_failed = 1; frame_tex_overflow++; return -1; }
    e = rect_new_entry();
    if (e < 0) { rect_failed = 1; frame_tex_overflow++; return -1; }
    {
        RectEntry *r = &rects[e];
        int u, h = rk_hash(rk, clut);
        r->rk = rk;
        r->clut = clut;
        r->gensum = gs;
        r->last_used = frame_num;
        r->unit = (uint16_t)s;
        r->nunits = (uint16_t)n;
        r->valid = 1;
        r->next = rect_bucket[h];
        rect_bucket[h] = (uint16_t)e;
        for (u = s; u < s + n; u++) runit_owner[u] = (uint16_t)e;
        frame_tex_rects++;
        frame_tex_bytes_used += rk_bytes(rk);
        tex_queue(e);
    }
    return e;
}

/* Copies count halfwords of PS1 texel row data starting at halfword hw of a 4bpp page row
 * (pages = 1) or of the 128-halfword row of an 8bpp page pair (pages = 2). */
ITCM_CODE static void copy_tpage_row(volatile uint16_t *dst, const uint16_t *p1, const uint16_t *p2,
                           int row, int hw, int count, int pages)
{
    int limit = pages * PAGE_W;
    while (count > 0) {
        const uint16_t *pg;
        int off, run;
        if (hw >= limit) { vram_zero_u16(dst, count); return; }
        pg  = (hw < PAGE_W) ? p1 : p2;
        off = hw & (PAGE_W - 1);
        run = PAGE_W - off;
        if (run > count) run = count;
        if (pg) vram_copy_u16(dst, pg + row * PAGE_W + off, run);
        else    vram_zero_u16(dst, run);
        dst += run; hw += run; count -= run;
    }
}

/* tex_fill: writes rows r0..r1-1 of rect rk to dst (VRAM or the staging buffer), dst being row r0. */
/* Fixed palette of full-brightness hues for the additive textures (32 for A3I5, 8 for A5I3). */
#define ADD_PAL_SLOT (N_PAL8_ALL - 1)   /* the last 8bpp CLUT slot is reserved for it */
static uint16_t add_pal[32];

#ifndef NDS_ADD_FMT
#define NDS_ADD_FMT 5
#endif
#if NDS_ADD_FMT != 5
static void add_pal_build(void)
{
    static const uint16_t hues[11] = { 0, 12, 24, 36, 48, 60, 90, 130, 180, 225, 285 };
    static const uint8_t  sats[3]  = { 31, 19, 9 };
    int i = 0, h, sidx;
    for (sidx = 0; sidx < 3; sidx++)
        for (h = 0; h < 11 && i < 31; h++) {
            int hue = hues[h], sec = hue / 60, f = (hue % 60) * 31 / 60;
            int mn = 31 - sats[sidx];
            int up = mn + (sats[sidx] * f) / 31, dn = 31 - (sats[sidx] * f) / 31;
            int r, g, b;
            switch (sec) {
            case 0:  r = 31; g = up; b = mn; break;
            case 1:  r = dn; g = 31; b = mn; break;
            case 2:  r = mn; g = 31; b = up; break;
            case 3:  r = mn; g = dn; b = 31; break;
            case 4:  r = up; g = mn; b = 31; break;
            default: r = 31; g = mn; b = dn; break;
            }
            add_pal[i++] = (uint16_t)RGB15(r, g, b);
        }
    add_pal[31] = RGB15(31, 31, 31);
}
#endif

#if NDS_ADD_FMT == 5
/* A5I3: 32 alpha levels, 8 colours. Additive glows need fine alpha more than many hues: with
 * 8 alpha levels a near-black texel still gets 1/7 alpha and darkens what is under it. The
 * hues are pale so the channels a glow does not add lose little. */
static void add_pal_build(void)
{
    static const uint8_t c[8][3] = {
        { 31, 31, 31 }, { 31, 21,  8 }, { 31, 29, 14 }, { 31, 10,  6 },
        { 27, 14, 31 }, { 12, 18, 31 }, { 12, 29, 31 }, { 14, 31, 14 },
    };
    int i;
    for (i = 0; i < 32; i++) add_pal[i] = (uint16_t)RGB15(c[i & 7][0], c[i & 7][1], c[i & 7][2]);
}

static uint8_t add_texel(uint16_t c)
{
    int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    int m = r > g ? r : g, i, best = 0, bestd = 0x7fffffff;
    if (b > m) m = b;
    if (m == 0) return 0;
    r = r * 31 / m; g = g * 31 / m; b = b * 31 / m;
    for (i = 0; i < 8; i++) {
        uint16_t p = add_pal[i];
        int dr = r - (p & 31), dg = g - ((p >> 5) & 31), db = b - ((p >> 10) & 31);
        int d = dr * dr + dg * dg + db * db;
        if (d < bestd) { bestd = d; best = i; }
    }
    return (uint8_t)((m << 3) | best);
}
#else
/* A3I5 texel for PS1 colour c (alpha 0..7 -> 0..31, index into add_pal). */
static uint8_t add_texel(uint16_t c)
{
    int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    int m = r > g ? r : g, a, eff, i, best = 0, bestd = 0x7fffffff;
    if (b > m) m = b;
    if (m == 0) return 0;
    a = (m * 7 + 30) / 31;               /* ceil: eff >= m */
    eff = (a * 31 + 6) / 7;
    r = r * 31 / eff; g = g * 31 / eff; b = b * 31 / eff;
    for (i = 0; i < 32; i++) {
        uint16_t p = add_pal[i];
        int dr = r - (p & 31), dg = g - ((p >> 5) & 31), db = b - ((p >> 10) & 31);
        int d = dr * dr + dg * dg + db * db;
        if (d < bestd) { bestd = d; best = i; }
    }
    return (uint8_t)((a << 5) | best);
}
#endif

static void tex_fill_add(volatile uint16_t *dst, uint32_t rk, uint16_t clut, int r0, int r1)
{
    int key = rk_key(rk), u0 = rk_u0(rk), v0 = rk_vmin(rk);
    int W = 8 << rk_wlog(rk), row, u, n, tp8 = key >> 5;
    int cx = (clut & 0x3f) << 4, cy = (clut >> 6) & 0x1ff;
    const uint16_t *p1 = vram_pages[key_page(key, 0)];
    const uint16_t *p2 = tp8 ? vram_pages[key_page(key, 1)] : NULL;
    static uint8_t lut[256];   /* kept between the slices of one texture; not on the interrupt stack */
    n = tp8 ? 256 : 16;
    if (r0 == 0) for (u = 0; u < n; u++) lut[u] = add_texel(gam15(shadow_read_u16(cx + u, cy)));
    for (row = r0; row < r1; row++) {
        int vr = ((v0 + row) & 255) * PAGE_W;
        for (u = 0; u < W; u += 2) {
            uint8_t t[2];
            int k;
            for (k = 0; k < 2; k++) {
                int tu = u0 + u + k, idx = 0;
                if (!tp8) {
                    if (tu < 256 && p1) idx = (p1[vr + (tu >> 2)] >> ((tu & 3) * 4)) & 15;
                } else if (tu < 256) {
                    int hw = tu >> 1;
                    const uint16_t *pg = hw < PAGE_W ? p1 : p2;
                    if (pg) idx = (pg[vr + (hw & (PAGE_W - 1))] >> ((tu & 1) * 8)) & 255;
                }
                t[k] = lut[idx];
            }
            *dst++ = (uint16_t)(t[0] | (t[1] << 8));
        }
    }
}

static void tex_fill_mix(volatile uint16_t *dst, uint32_t rk, uint16_t clut, int r0, int r1)
{
    int key = rk_key(rk), u0 = rk_u0(rk), v0 = rk_vmin(rk);
    int W = 8 << rk_wlog(rk), row, u;
    int cx = (clut & 0x3f) << 4, cy = (clut >> 6) & 0x1ff;
    const uint16_t *p1 = vram_pages[key_page(key, 0)];
    uint8_t lut[16];
    for (u = 0; u < 16; u++) {
        uint16_t c = shadow_read_u16(cx + u, cy);
        lut[u] = (uint8_t)(((c == 0) ? 0 : (c & 0x8000) ? MIX_STP_ALPHA : 7) << 5 | u);
    }
    for (row = r0; row < r1; row++) {
        int vr = ((v0 + row) & 255) * PAGE_W;
        for (u = 0; u < W; u += 2) {
            int tu = u0 + u, i0 = 0, i1 = 0;
            if (p1 && tu < 256)     i0 = (p1[vr + (tu >> 2)] >> ((tu & 3) * 4)) & 15;
            if (p1 && tu + 1 < 256) i1 = (p1[vr + ((tu + 1) >> 2)] >> (((tu + 1) & 3) * 4)) & 15;
            *dst++ = (uint16_t)(lut[i0] | (lut[i1] << 8));
        }
    }
}

ITCM_CODE static void tex_fill(volatile uint16_t *dst, uint32_t rk, uint16_t clut, int r0, int r1)
{
    int key = rk_key(rk), u0 = rk_u0(rk), v0 = rk_vmin(rk);
    int W = 8 << rk_wlog(rk), row;
    const uint16_t *p1 = vram_pages[key_page(key, 0)];

    if (rk & RK_ADD) { tex_fill_add(dst, rk, clut, r0, r1); return; }
    if (rk & RK_MIX) { tex_fill_mix(dst, rk, clut, r0, r1); return; }

    if ((key >> 5) == 0) {
        int nhw = W >> 2;
        for (row = r0; row < r1; row++, dst += nhw)
            copy_tpage_row(dst, p1, NULL, (v0 + row) & 255, u0 >> 2, nhw, 1);
    } else {
        const uint16_t *p2 = vram_pages[key_page(key, 1)];
        int nhw = W >> 1;
        for (row = r0; row < r1; row++, dst += nhw)
            copy_tpage_row(dst, p1, p2, (v0 + row) & 255, u0 >> 1, nhw, 2);
    }
}

/* ---------------------------------------------------------------------------------------- 3D Palette Cache */
/* VRAM_E = 64 KB (0x06880000):
 *   4bpp CLUTs: 128 sets x 8 ways x 32 B = 32 KB (0x0000..0x7FFF)
 *   8bpp CLUTs: 64 x 512 B, fully associative   = 32 KB (0x8000..0xFFFF)
 * Slots used this frame are never replaced within the frame.
 */
#define PAL4_SETS 128   /* 8 ways: with 4, town and dungeon frames overflowed a set now and then */
#define PAL4_WAYS 8
#define N_PAL4    (PAL4_SETS * PAL4_WAYS)
#define N_PAL8    (N_PAL8_ALL - 1)   /* the last slot holds add_pal */

typedef struct {
    uint16_t clut;
    uint16_t row_gen;
    uint32_t last_used;
    uint8_t  valid;
    uint8_t  color0_trans;
    uint8_t  all_stp;    /* every non-0x0000 entry has the STP bit: semi applies to all texels */
    uint8_t  any_stp;    /* some non-0x0000 entry has it */
} PalSlot;

static PalSlot  pal4_slots[N_PAL4];
static PalSlot  pal8_slots[N_PAL8];
static uint16_t pal_upq[N_PAL4 + N_PAL8]; /* slot index; 8bpp slots are N_PAL4 + i */
static int32_t  pal_upq_stage[N_PAL4 + N_PAL8];
static int      n_pal_upq;

static inline int pal4_set(uint16_t clut)
{
    return (int)((((uint32_t)clut * 40503u) >> 8) & (PAL4_SETS - 1));
}

ITCM_CODE static int pal_find(int tp, uint16_t clut)
{
    int i;
    if (tp == 0) {
        int base = pal4_set(clut) * PAL4_WAYS;
        for (i = base; i < base + PAL4_WAYS; i++)
            if (pal4_slots[i].valid == 1 && pal4_slots[i].clut == clut) return i;
    } else {
        for (i = 0; i < N_PAL8; i++)
            if (pal8_slots[i].valid == 1 && pal8_slots[i].clut == clut) return N_PAL4 + i;
    }
    return -1;
}

/* Translucent polygons are not Y-sorted (GL_TRANS_MANUALSORT on every swap): the order table is a painter's
 * order and translucent polygons do not write depth, so the DS's automatic sort drew panel backgrounds over
 * the see-through inventory squares above them (some squares dark, the others not). */

/* PS1 blends a semi-transparent textured primitive only on texels whose colour has the STP
 * bit; others stay opaque and 0x0000 is transparent. The DS blends whole polygons, so a
 * semi primitive is drawn translucent only when all its opaque colours carry STP. Mixed
 * palettes (cursor highlight outlines) draw opaque. That rule applies with NDS_ADD_MODE 0 only:
 * the default (1) blends every semi primitive, as the browser build does, so menu panels are
 * see-through and glows are additive. */
ITCM_CODE static void pal_queue(int idx, const PalSlot *ps)
{
    int n = (idx >= N_PAL4) ? 256 : 16, i;
    int cx = (ps->clut & 0x3f) << 4;
    int cy = (ps->clut >> 6) & 0x1ff;
    pal_upq[n_pal_upq] = (uint16_t)idx;
    pal_upq_stage[n_pal_upq] = -1;
    queue_bytes += (uint32_t)n * 2u;
    if (stage_used + (uint32_t)n * 2u <= STAGE_BYTES) {
        uint16_t *d = (uint16_t *)((uint8_t *)stage_buf + stage_used);
        for (i = 0; i < n; i++) d[i] = gam15(shadow_read_u16(cx + i, cy));
        pal_upq_stage[n_pal_upq] = (int32_t)stage_used;
        stage_used += (uint32_t)n * 2u;
    }
    n_pal_upq++;
}

ITCM_CODE static void pal_scan(PalSlot *ps, int n)
{
    int cx = (ps->clut & 0x3f) << 4;
    int cy = (ps->clut >> 6) & 0x1ff;
    int i, any = 0, all = 1, stp = 0;
    for (i = 0; i < n; i++) {
        uint16_t c = shadow_read_u16(cx + i, cy);
        if (c == 0x0000) continue;
        any = 1;
        if (c & 0x8000) stp = 1;
        else            all = 0;
    }
    ps->color0_trans = (shadow_read_u16(cx, cy) == 0x0000) ? 1 : 0;
    ps->all_stp = (uint8_t)(any && all);
    ps->any_stp = (uint8_t)stp;
}

ITCM_CODE static int pal_need(uint16_t tpage, uint16_t clut)
{
    int tp = (tpage >> 7) & 3, idx, i, lo, n;
    PalSlot *slots, *ps;
    uint16_t rg = clut_row_gen[(clut >> 6) & 0x1ff];
    if (tp > 1) tp = 1;

    idx = pal_find(tp, clut);
    if (idx >= 0) {
        ps = (idx < N_PAL4) ? &pal4_slots[idx] : &pal8_slots[idx - N_PAL4];
        if (ps->last_used == frame_num) return idx;
        if (ps->row_gen == rg) { ps->last_used = frame_num; return idx; }
        if (ON_SCREEN(ps->last_used)) {
            ps->valid = 2; /* on screen: keep as a zombie, rebuild the CLUT in another slot */
        } else {
            ps->last_used = frame_num;
            ps->row_gen = rg;
            pal_scan(ps, tp ? 256 : 16);
            pal_queue(idx, ps);
            return idx;
        }
    }

    if (tp == 0) { slots = pal4_slots; lo = pal4_set(clut) * PAL4_WAYS; n = PAL4_WAYS; }
    else         { slots = pal8_slots; lo = 0; n = N_PAL8; }
    {
        int best = -1;
        uint32_t best_lu = 0xffffffffu;
        for (i = lo; i < lo + n; i++) {
            uint32_t lu = slots[i].valid ? slots[i].last_used + 1 : 0;
            if (slots[i].valid && IN_USE(slots[i].last_used)) continue;
            if (lu < best_lu) { best_lu = lu; best = i; }
        }
        if (best < 0) {
            /* Every candidate is in use: overwrite one and count it. */
            frame_pal_overflow++;
            best = lo;
        }
        ps = &slots[best];
        ps->valid = 1;
        ps->clut = clut;
        ps->row_gen = rg;
        ps->last_used = frame_num;
        pal_scan(ps, tp ? 256 : 16);
        idx = (tp == 0) ? best : N_PAL4 + best;
        pal_queue(idx, ps);
    }
    return idx;
}

/* VRAM uploads. The CPU can only write a bank mapped to LCD, which hides it from the 3D
 * renderer, and the renderer is idle only from line 192 to about 214. So uploads go out from
 * the VBlank IRQ inside that window, in chunks, over as many VBlanks as they need. Entries the
 * frame on screen samples are never written (IN_USE, copy on write), and the swap for the new
 * frame is issued from the IRQ once its data is complete.
 *   gx_state 0: idle; 1: uploads pending, frame not flushed; 2: flushed, waiting for the swap. */
static volatile int gx_state = 0;
static int up_tex_i, up_pal_i, up_bulk;
static uint32_t up_tex_off;
static uint32_t frame_commit_vbl = 0;   /* VBlanks the last upload batch took */
static volatile uint32_t commit_vbl_acc = 0;

/* Hardware health counters, summarised in the log ([hw] lines) and readable over the bench IPC. */
volatile uint32_t nds_hw[8];   /* 0 repacks, 1 late uploads (a bank still held when 3D drawing starts), 2 worst line
                                * after line 192 a bank was given back, 3 frames with unfinished lines, 4 textures converted
                                * in VBlank, 5 frames with too many polygons, 6 VBlank interrupts that came too late to
                                * upload anything (harmless: nothing is touched) */

int nds_gpu_busy(void) { return gx_state; }

static inline int in_upload_window(void)
{
    int v = REG_VCOUNT;
    return v >= 192 && v < 207;   /* drawing starts at 214; a 2 KB copy takes 2 to 3 lines */
}

/* A piece that has to be converted first (a texture or palette that did not fit in the staging buffer) is built
 * here while every bank still belongs to the 3D engine, then copied like any other. Converting can take far longer
 * than the upload window (an additive 8bpp texture: tens of lines), so a bank is never held while it runs. */
#define SLICE_BYTES 512u
static uint32_t slice_buf[(SLICE_BYTES + 256u) / 4];   /* whole rows: up to one row (256 bytes) over */
static uint32_t slice_len;   /* bytes waiting in slice_buf, 0 = none */
static int      slice_rows;  /* texture slices: the row after the last one in slice_buf */

/* Lines since the start of VBlank (line 192); 3D drawing starts at 22 (line 214). */
static inline int vblank_line(void)
{
    int v = REG_VCOUNT;
    return v >= 192 ? v - 192 : v + 71;
}

/* Hands banks back to the 3D engine and checks that it was in time. */
static inline void upload_check(void)
{
    int v = vblank_line();
    if (up_bulk) return;
    if (v >= 22) nds_hw[1]++;
    if ((uint32_t)v > nds_hw[2]) nds_hw[2] = (uint32_t)v;
}

/* One piece into texture VRAM. The window is checked right before the banks are taken; a copy of at most 2 KB
 * takes 2 to 3 lines. Returns 0 (nothing done) outside the window. */
ITCM_CODE static int tex_copy(volatile uint16_t *dst, const void *src, uint32_t bytes)
{
    if (!up_bulk && !in_upload_window()) return 0;
    vramSetBankA(VRAM_A_LCD);
    vramSetBankB(VRAM_B_LCD);
    vramSetBankC(VRAM_C_LCD);
    vramSetBankD(VRAM_D_LCD);
    vram_copy_u16(dst, (const uint16_t *)src, (int)(bytes / 2));
    vramSetBankA(VRAM_A_TEXTURE_SLOT0);
    vramSetBankB(VRAM_B_TEXTURE_SLOT1);
    vramSetBankC(VRAM_C_TEXTURE_SLOT2);
    vramSetBankD(VRAM_D_TEXTURE_SLOT3);
    upload_check();
    return 1;
}

ITCM_CODE static int pal_upload(int idx, int32_t stage_off)
{
    int tp = idx >= N_PAL4;
    PalSlot *ps = tp ? &pal8_slots[idx - N_PAL4] : &pal4_slots[idx];
    int cx = (ps->clut & 0x3f) << 4;
    int cy = (ps->clut >> 6) & 0x1ff;
    int n = tp ? 256 : 16, i;
    uint32_t off = tp ? 0x8000u + (uint32_t)(idx - N_PAL4) * 512u : (uint32_t)idx * 32u;
    const uint16_t *src;
    /* Runs in the VBlank IRQ on the interrupted task's (small) stack: no local buffers. */
    if (stage_off >= 0) src = (const uint16_t *)((const uint8_t *)stage_buf + stage_off);
    else {
        uint16_t *d = (uint16_t *)slice_buf;
        for (i = 0; i < n; i++) d[i] = gam15(shadow_read_u16(cx + i, cy));
        src = d;
    }
    if (!up_bulk && !in_upload_window()) return 0;
    vramSetBankE(VRAM_E_LCD);
    vram_copy_u16((volatile uint16_t *)(0x06880000u + off), src, n);
    vramSetBankE(VRAM_E_TEX_PALETTE);
    upload_check();
    frame_pal_uploads++;
    return 1;
}

ITCM_CODE static int vram_commit_step(void)
{
    /* Late interrupt: nothing is left of the window. */
    if (!up_bulk && !in_upload_window()) { nds_hw[6]++; return 0; }
    while (up_tex_i < n_tex_upq) {
        int e = tex_upq[up_tex_i];
        int32_t off = tex_upq_stage[up_tex_i];
        const RectEntry *r = &rects[e];
        uint32_t bytes = (rk_bytes(r->rk) + 3u) & ~3u, chunk;
        volatile uint16_t *dst = (volatile uint16_t *)(0x06800000u + (uint32_t)r->unit * RECT_UNIT);
        if (!up_bulk && !in_upload_window()) return 0;
        if (!r->valid) { up_tex_i++; up_tex_off = 0; slice_len = 0; continue; }
        if (off < 0) {
            /* Did not fit in the staging buffer: convert it here, a few rows at a time (up_tex_off counts rows). */
            int h = rk_h(r->rk), rb = (int)(rk_bytes(r->rk) / (uint32_t)h), r0 = (int)up_tex_off;
            if (!slice_len) {
                slice_rows = r0 + ((int)SLICE_BYTES + rb - 1) / rb;
                if (slice_rows > h) slice_rows = h;
                tex_fill((volatile uint16_t *)slice_buf, r->rk, r->clut, r0, slice_rows);
                slice_len = (uint32_t)((slice_rows - r0) * rb);
                if (r0 == 0) nds_hw[4]++;
            }
            if (!tex_copy(dst + r0 * rb / 2, slice_buf, (slice_len + 3u) & ~3u)) return 0;
            slice_len = 0;
            up_tex_off = (uint32_t)slice_rows;
            if (slice_rows >= h) { up_tex_i++; up_tex_off = 0; frame_tex_up_bytes += bytes; }
            continue;
        }
        chunk = bytes - up_tex_off;
        if (chunk > 2048u) chunk = 2048u;
        if (!tex_copy(dst + up_tex_off / 2, (const uint8_t *)stage_buf + off + up_tex_off, chunk)) return 0;
        up_tex_off += chunk;
        if (up_tex_off >= bytes) { up_tex_i++; up_tex_off = 0; frame_tex_up_bytes += bytes; }
    }
    while (up_pal_i < n_pal_upq) {
        if (!up_bulk && !in_upload_window()) return 0;
        if (!pal_upload(pal_upq[up_pal_i], pal_upq_stage[up_pal_i])) return 0;
        up_pal_i++;
    }
    return 1;
}

static volatile int movie_blank;
ITCM_CODE void nds_gpu_vblank(void)
{
    if (gx_state == 2) {
        if (!(GFX_STATUS & (1u << 27))) {
            gx_state = 0; /* swap done */
            if (movie_blank && --movie_blank == 0) REG_MASTER_BRIGHT = 0;
        }
        return;
    }
    if (gx_state != 1) return;
    commit_vbl_acc++;
    if (!vram_commit_step()) return;
    {
        n_tex_upq = 0;
        n_pal_upq = 0;
        GFX_FLUSH = GL_TRANS_MANUALSORT;     /* swap at the next VBlank */
        gx_state = 2;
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

    tex_flush_all();
    memset(pal4_slots, 0, sizeof pal4_slots);
    memset(pal8_slots, 0, sizeof pal8_slots);

    videoSetMode(MODE_0_3D);
    vramSetBankA(VRAM_A_TEXTURE_SLOT0);
    vramSetBankB(VRAM_B_TEXTURE_SLOT1);
    vramSetBankC(VRAM_C_TEXTURE_SLOT2);
    vramSetBankD(VRAM_D_TEXTURE_SLOT3);
    vramSetBankE(VRAM_E_TEX_PALETTE);

    add_pal_build();
    vramSetBankE(VRAM_E_LCD);
    vram_copy_u16((volatile uint16_t *)(0x06880000u + 0x8000u + ADD_PAL_SLOT * 512u), add_pal, 32);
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

/* ---------------------------------------------------------------------------------------- movies (nds_fmv.c) */
static volatile int movie_blank;   /* screen kept black after a movie until this many frames have been swapped in */

void *nds_gpu_movie_begin(void)
{
    while (gx_state) swiWaitForVBlank();
    setBrightness(1, -16);
    vramSetBankA(VRAM_A_LCD);
    vramSetBankB(VRAM_B_LCD);
    dmaFillWords(0, (void *)0x06800000, 256 * 1024);
    vramSetBankA(VRAM_A_MAIN_BG_0x06000000);
    vramSetBankB(VRAM_B_MAIN_BG_0x06020000);
    movie_blank = 0;
    setBrightness(1, 0);
    return stage_buf;
}

void nds_gpu_movie_end(void)
{
    setBrightness(1, -16);
    swiWaitForVBlank();
    REG_BG2CNT = 0;
    videoSetMode(MODE_0_3D);
    vramSetBankA(VRAM_A_TEXTURE_SLOT0);
    vramSetBankB(VRAM_B_TEXTURE_SLOT1);
    tex_flush_all();
    stage_used = 0;
    movie_blank = 2;
}

/* ---------------------------------------------------------------------------------------- OT Walker */
static inline uint32_t ps1_untex_color(uint32_t rgb0)
{
    uint32_t r = gam[(rgb0 & 0xff) >> 3];
    uint32_t g = gam[((rgb0 >> 8) & 0xff) >> 3];
    uint32_t b = gam[((rgb0 >> 16) & 0xff) >> 3];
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

#define UC(word) ps1_untex_color(add_cscale == 256 ? (word) : add_scale(word))
#define TC(word, raw) ps1_tex_color(add_cscale == 256 ? (word) : add_scale(word), raw)

static inline void gx_vtx(int16_t x, int16_t y, int16_t z)
{
    GFX_VERTEX16 = ((uint32_t)(uint16_t)y << 16) | (uint16_t)x;
    GFX_VERTEX16 = (uint32_t)(uint16_t)z;
}

#define MMIO_GX_VERTEX_XY (*(volatile uint32_t *)0x04000494)

/* A vertex at the previous one's depth: one word, x and y as the primitive stores them. */
static inline void gx_vtx_xy(uint32_t xy)
{
    MMIO_GX_VERTEX_XY = xy;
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
static int      prim_dump_frame = 0;  /* debug: log every primitive of selected frames */
static uint32_t frame_poly_last = 0;
volatile int nds_gpu_dump_request = 0;
static uint16_t dumped_cluts[64];
static int n_dumped_cluts = 0;

/* debug: screen bbox of a primitive (PS1 coords) */
static void prim_bbox(uint32_t op, const uint32_t *w, int *bb)
{
    int idx[4], n = 0, i;
    switch (op) {
    case 0x24: idx[0] = 2; idx[1] = 4; idx[2] = 6; n = 3; break;
    case 0x2c: idx[0] = 2; idx[1] = 4; idx[2] = 6; idx[3] = 8; n = 4; break;
    case 0x34: idx[0] = 2; idx[1] = 5; idx[2] = 8; n = 3; break;
    case 0x3c: idx[0] = 2; idx[1] = 5; idx[2] = 8; idx[3] = 11; n = 4; break;
    case 0x20: idx[0] = 2; idx[1] = 3; idx[2] = 4; n = 3; break;
    case 0x28: idx[0] = 2; idx[1] = 3; idx[2] = 4; idx[3] = 5; n = 4; break;
    case 0x30: idx[0] = 2; idx[1] = 4; idx[2] = 6; n = 3; break;
    case 0x38: idx[0] = 2; idx[1] = 4; idx[2] = 6; idx[3] = 8; n = 4; break;
    default: idx[0] = 2; n = 1; break;
    }
    bb[0] = bb[1] = 32767; bb[2] = bb[3] = -32768;
    for (i = 0; i < n; i++) {
        int x = (int16_t)(w[idx[i]] & 0xffff), y = (int16_t)(w[idx[i]] >> 16);
        if (x < bb[0]) bb[0] = x;
        if (y < bb[1]) bb[1] = y;
        if (x > bb[2]) bb[2] = x;
        if (y > bb[3]) bb[3] = y;
    }
}

static void dump_clut_once(uint16_t clut)
{
    int k, cx = (clut & 0x3f) << 4, cy = (clut >> 6) & 0x1ff;
    char b[120], *q = b;
    for (k = 0; k < n_dumped_cluts; k++) if (dumped_cluts[k] == clut) return;
    if (n_dumped_cluts < 64) dumped_cluts[n_dumped_cluts++] = clut;
    q += snprintf(q, 20, "[pc] %04x", clut);
    for (k = 0; k < 16; k++) q += snprintf(q, 8, " %04x", shadow_read_u16(cx + k, cy));
    nds_debug_puts(b);
}
static uint32_t frame_bind_fail = 0, frame_add_tex = 0, frame_add_untex = 0;
static int      last_bound_rect = -1;
static uint16_t last_bound_clut = 0;
static int      last_bound_semi = 0;
static int      cur_ubase = 0, cur_vbase = 0;  /* texel origin of the bound rect */

static inline int16_t lo16(uint32_t w) { return (int16_t)(w & 0xffff); }
static inline int16_t hi16(uint32_t w) { return (int16_t)(w >> 16); }
static inline int uv_u(uint32_t w) { return (int)(w & 0xff); }
static inline int uv_v(uint32_t w) { return (int)((w >> 8) & 0xff); }

/* Texel coordinate relative to the bound rect. */
#define UV(word) gx_uv(uv_u(word) - cur_ubase, uv_v(word) - cur_vbase)

#define OT_STEP_CAP  8192
#define OT_POLY_CAP  2000

/* Texture page, CLUT and uv bounds of a textured primitive; returns 0 for anything else.
 * Updates cur_tpage the way the PS1 GPU does (textured polygons set the texpage). Both
 * passes use this, so they agree on every rectangle. */
ITCM_CODE static int prim_tex(uint32_t op, const uint32_t *w, uint16_t *cur_tpage, PrimTex *t)
{
    int uvw[4], n = 0, i;
    switch (op) {
    case 0x24: /* POLY_FT3 */
        *cur_tpage = (uint16_t)(w[5] >> 16);
        uvw[0] = 3; uvw[1] = 5; uvw[2] = 7; n = 3;
        break;
    case 0x2c: /* POLY_FT4 */
        *cur_tpage = (uint16_t)(w[5] >> 16);
        uvw[0] = 3; uvw[1] = 5; uvw[2] = 7; uvw[3] = 9; n = 4;
        break;
    case 0x34: /* POLY_GT3 */
        *cur_tpage = (uint16_t)(w[6] >> 16);
        uvw[0] = 3; uvw[1] = 6; uvw[2] = 9; n = 3;
        break;
    case 0x3c: /* POLY_GT4 */
        *cur_tpage = (uint16_t)(w[6] >> 16);
        uvw[0] = 3; uvw[1] = 6; uvw[2] = 9; uvw[3] = 12; n = 4;
        break;
    case 0x64: /* SPRT */
    case 0x74: /* SPRT_8 */
    case 0x7c: /* SPRT_16 */
        {
            int sw = (op == 0x64) ? lo16(w[4]) : ((op == 0x74) ? 8 : 16);
            int sh = (op == 0x64) ? hi16(w[4]) : sw;
            t->tpage = *cur_tpage;
            t->clut = (uint16_t)(w[3] >> 16);
            t->umin = uv_u(w[3]);
            t->vmin = uv_v(w[3]);
            t->umax = t->umin + (sw > 0 ? sw : 1);
            t->vmax = t->vmin + (sh > 0 ? sh : 1);
            /* the PS1 wraps; a wrapping sprite gets the whole axis */
            if (t->umax > 255) { t->umax = 255; if (t->umin + sw > 256) t->umin = 0; }
            if (t->vmax > 255) { t->vmax = 255; if (t->vmin + sh > 256) t->vmin = 0; }
        }
        return 1;
    default:
        return 0;
    }
    t->tpage = *cur_tpage;
    t->clut = (uint16_t)(w[3] >> 16);
    t->umin = t->vmin = 255;
    t->umax = t->vmax = 0;
    for (i = 0; i < n; i++) {
        int u = uv_u(w[uvw[i]]), v = uv_v(w[uvw[i]]);
        if (u < t->umin) t->umin = u;
        if (u > t->umax) t->umax = u;
        if (v < t->vmin) t->vmin = v;
        if (v > t->vmax) t->vmax = v;
    }
    return 1;
}

/* Additive (ABR 1) semi primitive: drawn with the A3I5 variant. NDS_ADD_MODE 1 treats every
 * ABR 1 primitive as additive, as the browser build (PsyCross) does: the glow CLUTs are not
 * all STP. Mode 0 needs an all-STP palette, as the PS1 rules say for the whole polygon. */
#ifndef NDS_ADD_MODE
#define NDS_ADD_MODE 1
#endif
static int prim_is_add(const PrimTex *t, int semi)
{
    int tp = (t->tpage >> 7) & 3, pidx;
    if (!semi || ((t->tpage >> 5) & 3) != 1) return 0;
    if (NDS_ADD_MODE == 1) return 1;
    if (tp > 1) tp = 1;
    pidx = pal_find(tp, t->clut);
    if (pidx < 0) return 0;
    return pidx < N_PAL4 ? pal4_slots[pidx].all_stp : pal8_slots[pidx - N_PAL4].all_stp;
}

/* 0 plain, 1 additive, 2 mixed-STP 4bpp (average-blend semi with STP on some colours only). */
static int prim_variant(const PrimTex *t, int semi)
{
    int abr = (t->tpage >> 5) & 3, pidx;
    if (prim_is_add(t, semi)) return 1;
    /* ABR 0 only: the subtract panels (in-game menu, belt) have mixed palettes too, but are
     * drawn see-through as in the browser build. */
    if (!semi || abr != 0 || ((t->tpage >> 7) & 3) != 0) return 0;
    pidx = pal_find(0, t->clut);
    if (pidx < 0) return 0;
    return (pal4_slots[pidx].any_stp && !pal4_slots[pidx].all_stp) ? 2 : 0;
}

/* Vertex colour scale (8.8) for additive primitives: the brightness goes into polygon alpha. */
static uint32_t add_cscale = 256;

static inline uint32_t add_scale(uint32_t rgb)
{
    uint32_t r = ((rgb & 0xff) * add_cscale) >> 8, g = (((rgb >> 8) & 0xff) * add_cscale) >> 8;
    uint32_t b = (((rgb >> 16) & 0xff) * add_cscale) >> 8;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return r | (g << 8) | (b << 16);
}

static inline int rgb_max(uint32_t rgb)
{
    int r = rgb & 0xff, g = (rgb >> 8) & 0xff, b = (rgb >> 16) & 0xff;
    int m = r > g ? r : g;
    return b > m ? b : m;
}

/* Brightest vertex colour of a textured primitive, as a grey RGB word: gouraud quads (the
 * menu and torch glows) fade to black at some corners, and DS polygon alpha is per polygon. */
static uint32_t prim_rgb_peak(int op, const uint32_t *w)
{
    int m = rgb_max(w[1]);
    if (op == 0x34 || op == 0x36 || op == 0x3c || op == 0x3e) {
        int k, n = (op >= 0x3c) ? 4 : 3, v;
        for (k = 1; k < n; k++) { v = rgb_max(w[1 + 3 * k]); if (v > m) m = v; }
    }
    return (uint32_t)m * 0x010101u;
}

/* Returns 0 when the rect or CLUT has no VRAM this frame; the caller skips the primitive. */
static int bind_tex_add(const PrimTex *t, uint32_t rgb0, int raw_tex, uint32_t *poly_id_ctr)
{
    int e, hlog = 0, alpha;
    uint32_t rk = prim_rect_key(t) | RK_ADD;
    e = rect_lookup(rk, t->clut);
    if (e < 0 || rects[e].last_used != frame_num) { last_bound_mode = 0; return 0; }
    while ((8 << hlog) < rk_h(rk)) hlog++;
    cur_ubase = rk_u0(rk);
    cur_vbase = rk_vmin(rk);
    /* PS1 modulation: 128 = 1.0. The brightness becomes polygon alpha, the colour stays full. */
    {
        int m = raw_tex ? 128 : rgb_max(rgb0);
        if (m < 4) m = 4;
        alpha = (m * 31) / 128;
        if (alpha > 30) alpha = 30;
        if (alpha < 1) alpha = 1;
        add_cscale = raw_tex ? 256 : (uint32_t)((128u << 8) / (uint32_t)m);
        if (add_cscale < 256) add_cscale = 256;
    }
    GFX_POLY_FORMAT = POLY_ALPHA(alpha) | POLY_ID(1 + ((*poly_id_ctr)++ % 61)) | POLY_CULL_NONE;
    GFX_TEX_FORMAT = ((uint32_t)rects[e].unit * RECT_UNIT >> 3)
                   | ((uint32_t)rk_wlog(rk) << 20) | ((uint32_t)hlog << 23)
                   | ((uint32_t)(NDS_ADD_FMT == 5 ? GL_RGB8_A5 : GL_RGB32_A3) << 26) | TEXGEN_TEXCOORD;
    GFX_PAL_FORMAT = (0x8000u + ADD_PAL_SLOT * 512u) >> 4;
    last_bound_mode = 0;   /* never reused by the plain path */
    return 1;
}

static int bind_tex_mix(const PrimTex *t, uint32_t *poly_id_ctr)
{
    int e, hlog = 0, pidx;
    uint32_t rk = prim_rect_key(t) | RK_MIX;
    pidx = pal_find(0, t->clut);
    e = rect_lookup(rk, t->clut);
    if (pidx < 0 || e < 0 || rects[e].last_used != frame_num) { last_bound_mode = 0; return 0; }
    while ((8 << hlog) < rk_h(rk)) hlog++;
    cur_ubase = rk_u0(rk);
    cur_vbase = rk_vmin(rk);
    GFX_POLY_FORMAT = POLY_ALPHA(31) | POLY_ID(1 + ((*poly_id_ctr)++ % 61)) | POLY_CULL_NONE;
    GFX_TEX_FORMAT = ((uint32_t)rects[e].unit * RECT_UNIT >> 3)
                   | ((uint32_t)rk_wlog(rk) << 20) | ((uint32_t)hlog << 23)
                   | ((uint32_t)GL_RGB32_A3 << 26) | TEXGEN_TEXCOORD;
    GFX_PAL_FORMAT = ((uint32_t)pidx * 32u) >> 4;
    last_bound_mode = 0;
    return 1;
}

/* Pass 1 leaves what it found in two unused halfwords of each textured quad (the PS1 pads after uv2 and uv3), so
 * that pass 2 does not look it all up again: the rect entry, and the CLUT slot with the variant above it. */
#define NOTE_E(w, op)   (((uint16_t *)(w))[(op) == 0x3c ? 19 : 15])   /* GT4: w[9] high, FT4: w[7] high */
#define NOTE_P(w, op)   (((uint16_t *)(w))[(op) == 0x3c ? 25 : 19])   /* GT4: w[12] high, FT4: w[9] high */
#define NOTE_NONE 0xffffu

/* Plain variant, with the rect entry and CLUT slot known. */
ITCM_CODE static int bind_rect(int e, int pidx, uint16_t clut, int abr, int semi, uint32_t rgb0, uint32_t *poly_id_ctr)
{
    int tp, color0_trans, h, hlog;
    uint32_t rk, tex_off, pal_off, tex_fmt;

    if (semi && abr == 3) {
        /* port tag for see-through menu backgrounds (dialog.cpp): translucent regardless of STP */
    } else if (NDS_ADD_MODE == 0 && semi && !(pidx < N_PAL4 ? pal4_slots[pidx].all_stp : pal8_slots[pidx - N_PAL4].all_stp)) {
        semi = 0;   /* PS1 rule: only STP texels blend (mixed palettes draw opaque) */
    }

    if (!semi && last_bound_mode == 2 && !last_bound_semi &&
        last_bound_rect == e && last_bound_clut == clut) {
        return 1;
    }

    rk = rects[e].rk;
    tp = (rk_key(rk) >> 5) != 0;
    tex_off = (uint32_t)rects[e].unit * RECT_UNIT;
    cur_ubase = rk_u0(rk);
    cur_vbase = rk_vmin(rk);
    h = rk_h(rk);
    hlog = h <= 8 ? 0 : 29 - __builtin_clz((unsigned)h - 1);   /* smallest 8 << hlog that holds h rows */
    if (tp == 0) {
        pal_off = (uint32_t)pidx * 32u;
        color0_trans = pal4_slots[pidx].color0_trans;
    } else {
        pal_off = 0x8000u + (uint32_t)(pidx - N_PAL4) * 512u;
        color0_trans = pal8_slots[pidx - N_PAL4].color0_trans;
    }

    tex_fmt = (tex_off >> 3)
            | ((uint32_t)rk_wlog(rk) << 20)
            | ((uint32_t)hlog << 23)
            | ((tp == 0 ? GL_RGB16 : GL_RGB256) << 26)
            | (color0_trans ? GL_TEXTURE_COLOR0_TRANSPARENT : 0)
            | TEXGEN_TEXCOORD;

    if (semi) {
        /* ABR 3 is B + F/4 on the PS1 (occupied inventory squares) and the menu background tag: half blend. */
        static const uint8_t abr_alpha[4] = { 15, 20, 15, 16 };
        int alpha = abr_alpha[abr];
        if (abr == 2) {
            /* B - F: a black overlay whose strength follows the vertex brightness (the in-game
             * menu panel is 0x202020, which leaves about a third of the scene). */
            alpha = rgb_max(rgb0) * 31 / 44;
            if (alpha < 2) alpha = 2;
            if (alpha > 30) alpha = 30;
            add_cscale = 0;
        }
        /* The DS skips a translucent pixel over one with the same polygon ID. Menu backgrounds (abr 3 with a wide
         * texture; the inventory's highlights are abr 3 too, from one texel) get an ID of their own, so that
         * nothing drawn on them can collide with the cycling ones. */
        int id = (abr == 3 && rk_wlog(rk) >= 2) ? 62 : 1 + ((*poly_id_ctr)++ % 61);
        GFX_POLY_FORMAT = POLY_ALPHA(alpha) | POLY_ID(id) | POLY_CULL_NONE;
    } else {
        GFX_POLY_FORMAT = POLY_ALPHA(31) | POLY_ID(0) | POLY_CULL_NONE;
    }
    GFX_TEX_FORMAT = tex_fmt;
    GFX_PAL_FORMAT = pal_off >> 4;

    last_bound_mode = 2;
    last_bound_rect = e;
    last_bound_clut = clut;
    last_bound_semi = semi;
    return 1;
}

ITCM_CODE static int bind_tex(const PrimTex *t, int semi, uint32_t rgb0, uint32_t *poly_id_ctr)
{
    int tp, e, pidx;

    tp = (t->tpage >> 7) & 3;
    if (tp > 1) tp = 1; /* 15bpp is not supported; treated as 8bpp */
    pidx = pal_find(tp, t->clut);
    if (pidx < 0) { last_bound_mode = 0; return 0; }
    e = rect_lookup(prim_rect_key(t), 0);
    if (e < 0 || rects[e].last_used != frame_num) { last_bound_mode = 0; return 0; }
    return bind_rect(e, pidx, t->clut, (t->tpage >> 5) & 3, semi, rgb0, poly_id_ctr);
}

/* A quad that pass 1 found the plain variant of: no second lookup. Returns 0 to take the general path. */
ITCM_CODE static int bind_noted(uint32_t op, const uint32_t *w, int semi, uint16_t *cur_tpage, uint32_t *poly_id_ctr)
{
    unsigned int e = NOTE_E(w, op), p = NOTE_P(w, op);
    uint16_t clut = (uint16_t)(w[3] >> 16), tpage = (uint16_t)(w[op == 0x3cu ? 6 : 5] >> 16);
    const PalSlot *ps;
    if (e == NOTE_NONE || (p >> 12) != 0) return 0;
    p &= 0x0fff;
    ps = p < N_PAL4 ? &pal4_slots[p] : &pal8_slots[p - N_PAL4];
    if (ps->valid != 1 || ps->clut != clut) return 0;   /* the set overflowed later in pass 1 */
    *cur_tpage = tpage;
    return bind_rect((int)e, (int)p, clut, (tpage >> 5) & 3, semi, semi ? prim_rgb_peak((int)op, w) : 0, poly_id_ctr);
}

/* m: brightest channel over the primitive's vertex colours (additive only). */
ITCM_CODE static void bind_untex(int semi, int abr, int m, uint32_t *poly_id_ctr)
{
    add_cscale = 256;
    if (semi && abr == 1) {
        int alpha;
        if (m < 8) m = 8;
        alpha = m >> 3;
        if (alpha > 30) alpha = 30;
        add_cscale = (uint32_t)((255u << 8) / (uint32_t)m);
        frame_add_untex++;
        GFX_POLY_FORMAT = POLY_ALPHA(alpha) | POLY_ID(1 + ((*poly_id_ctr)++ % 61)) | POLY_CULL_NONE;
        GFX_TEX_FORMAT = 0;
        last_bound_mode = 0;
        return;
    }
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


/* ---- Draw area (DR_AREA / DR_ENV) clipping.
 * GX has no scissor, so a clip rectangle is applied by loading a viewport covering it and a
 * projection mapping the same PS1 rectangle onto it: GX then clips geometry to the
 * rectangle. Screen position stays x * 0.8, y * 0.8 for every rectangle. */
static int clip_x0, clip_y0, clip_x1, clip_y1; /* DS pixels, exclusive end */
static int clip_empty;

static inline int sext11(uint32_t v) { return (int)((v & 0x400u) ? (v | ~0x7ffu) : v); }

static inline int ps1_to_ds(int v, int max)
{
    int d = (v <= 0) ? 0 : (v * 4) / 5; /* truncate: GX truncates vertex positions the same way */
    return d > max ? max : d;
}

ITCM_CODE static void gx_set_clip(int X0, int Y0, int X1, int Y1)
{
    int w, h;
    int32_t m0, m5, m12, m13;
    if (X0 == clip_x0 && Y0 == clip_y0 && X1 == clip_x1 && Y1 == clip_y1 && !clip_empty) return;
    if (X1 <= X0 || Y1 <= Y0) { clip_empty = 1; return; }
    clip_empty = 0;
    clip_x0 = X0; clip_y0 = Y0; clip_x1 = X1; clip_y1 = Y1;
    w = X1 - X0;
    h = Y1 - Y0;
    m0  = (int32_t)(134217728LL / (5 * w));
    m5  = -(int32_t)(134217728LL / (5 * h));
    m12 = (int32_t)(-4096LL * (2 * X0 + w) / w);
    m13 = (int32_t)(4096LL * (2 * Y0 + h) / h);
    glMatrixMode(GL_PROJECTION);
    MATRIX_LOAD4x4 = m0;  MATRIX_LOAD4x4 = 0;   MATRIX_LOAD4x4 = 0;    MATRIX_LOAD4x4 = 0;
    MATRIX_LOAD4x4 = 0;   MATRIX_LOAD4x4 = m5;  MATRIX_LOAD4x4 = 0;    MATRIX_LOAD4x4 = 0;
    MATRIX_LOAD4x4 = 0;   MATRIX_LOAD4x4 = 0;   MATRIX_LOAD4x4 = 4096; MATRIX_LOAD4x4 = 0;
    MATRIX_LOAD4x4 = m12; MATRIX_LOAD4x4 = m13; MATRIX_LOAD4x4 = 0;    MATRIX_LOAD4x4 = 4096;
    glMatrixMode(GL_MODELVIEW);
    GFX_VIEWPORT = (uint32_t)X0 | ((uint32_t)(192 - Y1) << 8) |
                   ((uint32_t)(X1 - 1) << 16) | ((uint32_t)(191 - Y0) << 24);
}

static inline const uint32_t *ot_words(uint32_t ptr)
{
    return (const uint32_t *)(0x02000000u | (ptr & 0x00ffffffu));
}

/* Pass 1: apply inline VRAM loads, then pin or allocate every texture rect and CLUT the
 * frame samples. */
ITCM_CODE static void ot_collect(uint32_t ot_addr)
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
            PrimTex t;
            if (cmd >= 0xe1u && cmd <= 0xe6u) {
                uint32_t k;
                for (k = 1; k <= len; k++)
                    if ((w[k] >> 24) == 0xe1u) cur_tpage = (uint16_t)(w[k] & 0x9ffu);
            } else if (cmd == 0xa0u && len >= 4) {
                int lx = (int16_t)(w[2] & 0xffff);
                int ly = (int16_t)(w[2] >> 16);
                int lw = (int16_t)(w[3] & 0xffff);
                int lh = (int16_t)(w[3] >> 16);
                nds_gpu_load_image(lx, ly, lw, lh, (const uint16_t *)&w[4]);
                frame_dr_loads++;
            } else if (prim_tex(cmd & 0xfcu, w, &cur_tpage, &t)) {
                int pidx = pal_need(t.tpage, t.clut);
                int variant = prim_variant(&t, (cmd & 0x02u) != 0);
                int e = tex_need(&t, variant);
                uint32_t op = cmd & 0xfcu;
                if (op == 0x3cu || op == 0x2cu) {
                    NOTE_E(w, op) = (uint16_t)(e < 0 ? NOTE_NONE : (uint32_t)e);
                    NOTE_P(w, op) = (uint16_t)(pidx | (variant << 12));
                }
            }
        }
        ptr = tag & 0x00ffffffu;
    }
}

/* Additive gouraud quad (menu and torch glows: bright centre vertex, dim or black corners). DS
 * polygon alpha is one value per polygon, so a single quad at the centre's alpha blends its dim
 * parts toward black: a dark ring. Split it into a GRID x GRID mesh and give each cell the alpha
 * of its brightest corner, the colour scaled up to match (dst*(1-a) + a*C ~ dst + src). */
#define ADD_GRID 4
static inline int lerp8(int a, int b, int f) { return a + (((b - a) * f) >> 8); }

ITCM_CODE static void draw_gt4_add(const uint32_t *w, int16_t z, uint32_t *poly_id_ctr)
{
    int px[ADD_GRID + 1][ADD_GRID + 1], py[ADD_GRID + 1][ADD_GRID + 1];
    int pu[ADD_GRID + 1][ADD_GRID + 1], pv[ADD_GRID + 1][ADD_GRID + 1];
    uint8_t pc[ADD_GRID + 1][ADD_GRID + 1][3];
    /* PS1 GT4 order: 0 top left, 1 top right, 2 bottom left, 3 bottom right */
    static const uint8_t cw[4] = { 1, 4, 7, 10 }, xw[4] = { 2, 5, 8, 11 }, tw[4] = { 3, 6, 9, 12 };
    int i, j, k;
    for (j = 0; j <= ADD_GRID; j++) {
        int fy = j * 256 / ADD_GRID;
        for (i = 0; i <= ADD_GRID; i++) {
            int fx = i * 256 / ADD_GRID, v[4];
            for (k = 0; k < 4; k++) v[k] = lo16(w[xw[k]]) * 256;
            px[j][i] = (lerp8(lerp8(v[0], v[1], fx), lerp8(v[2], v[3], fx), fy) + 128) >> 8;
            for (k = 0; k < 4; k++) v[k] = hi16(w[xw[k]]) * 256;
            py[j][i] = (lerp8(lerp8(v[0], v[1], fx), lerp8(v[2], v[3], fx), fy) + 128) >> 8;
            for (k = 0; k < 4; k++) v[k] = (uv_u(w[tw[k]]) - cur_ubase) * 16;
            pu[j][i] = lerp8(lerp8(v[0], v[1], fx), lerp8(v[2], v[3], fx), fy);
            for (k = 0; k < 4; k++) v[k] = (uv_v(w[tw[k]]) - cur_vbase) * 16;
            pv[j][i] = lerp8(lerp8(v[0], v[1], fx), lerp8(v[2], v[3], fx), fy);
            {
                int ch;
                for (ch = 0; ch < 3; ch++) {
                    int c[4];
                    for (k = 0; k < 4; k++) c[k] = (int)((w[cw[k]] >> (8 * ch)) & 0xff);
                    pc[j][i][ch] = (uint8_t)lerp8(lerp8(c[0], c[1], fx), lerp8(c[2], c[3], fx), fy);
                }
            }
        }
    }
    for (j = 0; j < ADD_GRID; j++)
        for (i = 0; i < ADD_GRID; i++) {
            static const int8_t cj[4] = { 0, 0, 1, 1 }, ci[4] = { 0, 1, 1, 0 };
            int m = 0, alpha, ch;
            uint32_t sc;
            for (k = 0; k < 4; k++)
                for (ch = 0; ch < 3; ch++)
                    if (pc[j + cj[k]][i + ci[k]][ch] > m) m = pc[j + cj[k]][i + ci[k]][ch];
            if (m == 0) continue;   /* adds nothing */
            if (m < 4) m = 4;
            alpha = (m * 31) / 128;
            if (alpha > 30) alpha = 30;
            if (alpha < 1) alpha = 1;
            sc = (uint32_t)((128u << 8) / (uint32_t)m);
            if (sc < 256) sc = 256;
            GFX_POLY_FORMAT = POLY_ALPHA(alpha) | POLY_ID(1 + ((*poly_id_ctr)++ % 61)) | POLY_CULL_NONE;
            GFX_BEGIN = GL_QUADS;
            for (k = 0; k < 4; k++) {
                int jj = j + cj[k], ii = i + ci[k];
                uint32_t r = (pc[jj][ii][0] * sc) >> 8, g = (pc[jj][ii][1] * sc) >> 8, b = (pc[jj][ii][2] * sc) >> 8;
                if (r > 255) r = 255;
                if (g > 255) g = 255;
                if (b > 255) b = 255;
                GFX_COLOR = ps1_tex_color(r | (g << 8) | (b << 16), 0);
                GFX_TEX_COORD = TEXTURE_PACK(pu[jj][ii], pv[jj][ii]);
                gx_vtx((int16_t)px[jj][ii], (int16_t)py[jj][ii], z);
            }
            GFX_END = 0;
        }
}

#define NDS_TICKS() ((uint16_t)TIMER_DATA(1))   /* 523656 Hz, started in nds_main.c */
extern unsigned long nds_prof_wait_ticks, nds_prof_vcd_worst;
static uint16_t draw_t0;
static uint32_t draw_ticks;
static uint32_t logic_ticks, logic_steps, logic_frames = 2, logic_calls, logic_seen;
static uint16_t logic_t0;
/* Game logic steps (game_logic in DIABLO.CPP): their CPU share and the game speed. The game does one step
 * per 2 VBlanks (Fast) or 3 (Normal) and at most one per pass of its loop, so a slow loop slows the game. */
void nds_logic_begin(int frames)
{
    static uint32_t last_vb = ~0u;
    uint32_t vb = nds_platform_vblanks();
    if (vb != last_vb) { last_vb = vb; logic_calls++; }   /* passes of the loop that ran logic */
    logic_frames = frames > 0 ? frames : 2;
    logic_t0 = NDS_TICKS();
    logic_seen++;
}
void nds_logic_end(void) { logic_ticks += (uint16_t)(NDS_TICKS() - logic_t0); logic_steps++; }

/* Debug dump of one textured primitive (nds_gpu_dump_request). */
__attribute__((noinline)) static void dump_tex_prim(uint32_t op, const uint32_t *w, const PrimTex *tp_, int semi)
{
    const PrimTex t = *tp_;
                    char b[160];
                    int tp = (t.tpage >> 7) & 3, bb[4];
                    int e = rect_lookup(prim_rect_key(&t), 0), pi = pal_find(tp > 1 ? 1 : tp, t.clut);
                    prim_bbox(op, w, bb);
                    snprintf(b, sizeof b, "[pt] op=%02x s=%d c=%06lx tp=%04x cl=%04x u%d-%d v%d-%d bb=%d,%d-%d,%d e=%d un=%d+%d pi=%d stp=%d",
                             (unsigned)op, semi, (unsigned long)(w[1] & 0xffffff), t.tpage, t.clut, t.umin, t.umax, t.vmin, t.vmax,
                             bb[0], bb[1], bb[2], bb[3], e, e < 0 ? -1 : rects[e].unit, e < 0 ? 0 : rects[e].nunits, pi,
                             pi < 0 ? -1 : (pi < N_PAL4 ? pal4_slots[pi].all_stp : pal8_slots[pi - N_PAL4].all_stp));
                    nds_debug_puts(b);
                    if (op == 0x3c || op == 0x2c) {
                        int a0 = 2, s4 = (op == 0x3c) ? 3 : 2;
                        snprintf(b, sizeof b, "[pv] %d,%d:%d,%d %d,%d:%d,%d %d,%d:%d,%d %d,%d:%d,%d",
                                 lo16(w[a0]), hi16(w[a0]), uv_u(w[a0 + 1]), uv_v(w[a0 + 1]),
                                 lo16(w[a0 + s4]), hi16(w[a0 + s4]), uv_u(w[a0 + s4 + 1]), uv_v(w[a0 + s4 + 1]),
                                 lo16(w[a0 + 2 * s4]), hi16(w[a0 + 2 * s4]), uv_u(w[a0 + 2 * s4 + 1]), uv_v(w[a0 + 2 * s4 + 1]),
                                 lo16(w[a0 + 3 * s4]), hi16(w[a0 + 3 * s4]), uv_u(w[a0 + 3 * s4 + 1]), uv_v(w[a0 + 3 * s4 + 1]));
                        nds_debug_puts(b);
                    }
                    if (op == 0x34 || op == 0x3c) {
                        char g[80];
                        snprintf(g, sizeof g, "[pg] %06lx %06lx %06lx %06lx", (unsigned long)(w[1] & 0xffffff),
                                 (unsigned long)(w[4] & 0xffffff), (unsigned long)(w[7] & 0xffffff),
                                 op == 0x3c ? (unsigned long)(w[10] & 0xffffff) : 0ul);
                        nds_debug_puts(g);
                    }
                    if (tp == 0) dump_clut_once(t.clut);
                }

/* The periodic [prof] and [hw] log lines. Rare: kept out of ITCM. */
__attribute__((noinline)) static void frame_log(uint32_t poly_count)
{

        static uint32_t last_log_ms = 0;
        static unsigned int last_vb = 0;
        static unsigned int ovf_logs = 0;
        static uint32_t last_frame = 0;
        extern unsigned char currlevel;
        uint32_t now_ms = nds_platform_ms();
        uint32_t dt = now_ms - last_log_ms;
        unsigned int vb = nds_platform_vblanks();
        unsigned int dvb = vb - last_vb;
        int u4 = __builtin_popcount(frame_used_t4);
        int u8 = __builtin_popcount(frame_used_t8);
        char buf[240];
        int is_ovf = (frame_tex_overflow || frame_pal_overflow || frame_tex_repack);
        if (!is_ovf || ovf_logs < 4) {
            if (is_ovf) ovf_logs++;
            last_log_ms = now_ms;
            last_vb = vb;
            snprintf(buf, sizeof buf,
                     "[prof] #%lu dvb=%u pg=%lu p=%lu u4=%d u8=%d rects=%lu tKB=%lu/512 upKB=%lu cv=%lu rp=%lu tov=%lu bf=%lu at=%lu au=%lu cow=%lu pup=%lu pov=%lu dr=%lu vcdS=%lu vcdMs=%lu liMs=%lu dt=%lums",
                     (unsigned long)frame_num, dvb, (unsigned long)pages_alloced, (unsigned long)poly_count, u4, u8,
                     (unsigned long)frame_tex_rects, (unsigned long)(frame_tex_bytes_used >> 10),
                     (unsigned long)(frame_tex_up_bytes >> 10), (unsigned long)frame_commit_vbl, (unsigned long)frame_tex_repack,
                     (unsigned long)frame_tex_overflow,
                     (unsigned long)frame_bind_fail, (unsigned long)frame_add_tex, (unsigned long)frame_add_untex, (unsigned long)frame_cow,
                     (unsigned long)frame_pal_uploads, (unsigned long)frame_pal_overflow,
                     (unsigned long)frame_dr_loads,
                     nds_prof_vcd_sectors, nds_prof_vcd_ms,
                     (unsigned long)frame_li_ms, (unsigned long)dt);
            printf("%s\n", buf);
            nds_debug_puts(buf);
            {
                extern volatile uint32_t nds_spu_gap_ms, nds_spu_underruns, nds_spu_ticks;
                uint32_t t = dt ? dt * 5237u / 1000u : 1;   /* ticks per 1/100 of the interval */
                if (!t) t = 1;
                snprintf(buf, sizeof buf,
                         "[hw] lvl=%d fps=%lu.%lu speed=%lu steps=%lu/%lu logic=%lu draw=%lu wait=%lu mix=%lu (pct) sndgap=%lums under=%lu sdworst=%lums late=%lu/%lu rp=%lu uns=%lu lines=%lu polys=%lu irqlate=%lu",
                         (int)currlevel, (unsigned long)((frame_num - last_frame) * 1000u / (dt ? dt : 1)),
                         (unsigned long)((frame_num - last_frame) * 10000u / (dt ? dt : 1) % 10),
                         (unsigned long)(dvb ? logic_steps * logic_frames * 100u / dvb : 0), (unsigned long)logic_steps, (unsigned long)logic_calls,
                         (unsigned long)(logic_ticks / t),
                         (unsigned long)(draw_ticks / t), (unsigned long)(nds_prof_wait_ticks / t), (unsigned long)(nds_spu_ticks / t),
                         (unsigned long)nds_spu_gap_ms, (unsigned long)nds_spu_underruns, nds_prof_vcd_worst,
                         (unsigned long)nds_hw[1], (unsigned long)nds_hw[2], (unsigned long)nds_hw[0], (unsigned long)nds_hw[4],
                         (unsigned long)nds_hw[3], (unsigned long)nds_hw[5], (unsigned long)nds_hw[6]);
                nds_debug_puts(buf);
                last_frame = frame_num;
                draw_ticks = nds_prof_wait_ticks = nds_spu_ticks = 0;
                logic_ticks = logic_steps = logic_calls = 0;
                nds_spu_gap_ms = nds_spu_underruns = nds_prof_vcd_worst = 0;
                memset((void *)nds_hw, 0, sizeof nds_hw);
            }
            nds_prof_vsync_calls = 0;
            nds_prof_spin_calls = 0;
            nds_prof_irq_calls = 0;
            nds_prof_rc2_ticks = 0;
            nds_prof_vcd_sectors = 0;
            nds_prof_vcd_ms = 0;
            frame_li_ms = 0;
        }
    }

ITCM_CODE void nds_gpu_draw_otag(uint32_t ot_addr)
{
    { extern volatile uint32_t nds_progress; nds_progress++; }
    uint32_t ptr = ot_addr;
    uint32_t steps = 0;
    uint32_t poly_count = 0;
    uint32_t poly_id_ctr = 0;
    uint16_t cur_tpage = 0;
    int16_t z = 3800;
    int add_grid = 0, variant = 0;
    int ax0 = 0, ay0 = 0, ax1 = 1023, ay1 = 511, ofx = 0, ofy = 0;

    /* Only an unfinished upload batch blocks (it owns the queues); a flushed frame waiting for
     * its swap does not, IN_USE covers both frames that can still be on screen. */
    {
        extern volatile int nds_where;
        uint16_t t0 = NDS_TICKS();
        nds_where = 3;
        while (gx_state == 1) swiWaitForVBlank();
        nds_where = 0;
        nds_prof_wait_ticks += (uint16_t)(NDS_TICKS() - t0);
        draw_t0 = NDS_TICKS();
        {   /* sticky 3D error flags: read and acknowledge */
            uint16_t c = GFX_CONTROL;
            if (c & BIT(12)) nds_hw[3]++;
            if (c & BIT(13)) nds_hw[5]++;
            GFX_CONTROL = c;
        }
    }
    frame_commit_vbl = commit_vbl_acc;
    commit_vbl_acc = 0;

    frame_num++;
    frame_tex_up_bytes = 0;
    frame_tex_bytes_used = 0;
    frame_tex_rects = 0;
    frame_tex_overflow = 0;
    frame_tex_repack = 0;
    frame_pal_uploads = 0;
    frame_pal_overflow = 0;
    frame_dr_loads = 0;
    frame_bind_fail = frame_add_tex = frame_add_untex = 0;
    frame_cow = 0;
    frame_used_t4 = 0;
    frame_used_t8 = 0;
    last_bound_mode = 0;
    last_bound_rect = -1;

    /* Pass 1: pin or allocate the working set; uploads are queued. */
    n_tex_upq = 0;
    n_pal_upq = 0;
    stage_used = 0;
    queue_bytes = 0;
    rect_failed = 0;
    ot_collect(ot_addr);
    if (rect_failed) {
        /* Fragmented or over budget: rebuild this frame's working set from an empty pool. */
        frame_tex_repack++; nds_hw[0]++;
        tex_flush_all();
        rect_failed = 0;
        frame_tex_overflow = 0;
        frame_tex_rects = 0;
        frame_tex_bytes_used = 0;
        ot_collect(ot_addr);
    }

    prim_dump_frame = nds_gpu_dump_request;
    nds_gpu_dump_request = 0;
    n_dumped_cluts = 0;
    if (prim_dump_frame) {
        extern unsigned short water_clut;
        char b[64];
        snprintf(b, sizeof b, "[pd] frame %lu water_clut=%04x", (unsigned long)frame_num, (unsigned)water_clut);
        nds_debug_puts(b);
    }

    /* Pass 2: GX commands only. */
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    clip_empty = 0;
    clip_x0 = -1;
    gx_set_clip(0, 0, 256, 192);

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
            PrimTex t;

            if (cmd >= 0xe1u && cmd <= 0xe6u) {
                uint32_t k;
                int area = 0;
                for (k = 1; k <= len; k++) {
                    uint32_t c = w[k];
                    switch (c >> 24) {
                    case 0xe1: cur_tpage = (uint16_t)(c & 0x9ffu); break;
                    case 0xe3: ax0 = (int)(c & 0x3ff); ay0 = (int)((c >> 10) & 0x1ff); area = 1; break;
                    case 0xe4: ax1 = (int)(c & 0x3ff); ay1 = (int)((c >> 10) & 0x1ff); area = 1; break;
                    case 0xe5: ofx = sext11(c & 0x7ff); ofy = sext11((c >> 11) & 0x7ff); area = 1; break;
                    default: break;
                    }
                }
                if (area) {
                    gx_set_clip(ps1_to_ds(ax0 - ofx, 256), ps1_to_ds(ay0 - ofy, 192),
                                ps1_to_ds(ax1 - ofx + 1, 256), ps1_to_ds(ay1 - ofy + 1, 192));
                    last_bound_mode = 0;
                }
            } else if (cmd == 0xa0u && len >= 4) {
                /* DR_LOAD was applied in pass 1. */
            } else if (prim_dump_frame && op != 0 && !((cmd & 0xe0u) == 0x20u && (cmd & 0x04u)) && !((cmd & 0xe0u) == 0x60u && (cmd & 0x04u))) {
                char b[112];
                int bb[4];
                prim_bbox(op, w, bb);
                snprintf(b, sizeof b, "[pu] op=%02x s=%d abr=%d c=%06lx bb=%d,%d-%d,%d len=%lu", (unsigned)op, semi, (cur_tpage >> 5) & 3,
                         (unsigned long)(w[1] & 0xffffff), bb[0], bb[1], bb[2], bb[3], (unsigned long)len);
                nds_debug_puts(b);
                goto untex_draw;
            } else if (clip_empty) {
                /* fully clipped */
            } else if (!prim_dump_frame && (op == 0x3c || op == 0x2c) &&
                       (add_cscale = 256, bind_noted(op, w, semi, &cur_tpage, &poly_id_ctr))) {
                if (op == 0x3c) goto quad_gt4;
                goto quad_ft4;
            } else if (prim_tex(op, w, &cur_tpage, &t)) {
                if (prim_dump_frame) dump_tex_prim(op, w, &t, semi);
                add_cscale = 256;
                add_grid = 0;
                variant = prim_variant(&t, semi);
                if (variant == 2) {
                    if (!bind_tex_mix(&t, &poly_id_ctr)) { frame_bind_fail++; ptr = next; continue; }
                } else if (variant == 1) {
                    add_grid = (op == 0x3c && !raw_tex);
                    if (!bind_tex_add(&t, prim_rgb_peak(op, w), raw_tex, &poly_id_ctr)) { frame_bind_fail++; ptr = next; continue; }
                    frame_add_tex++;
                } else if (!bind_tex(&t, semi, prim_rgb_peak(op, w), &poly_id_ctr)) {
                    frame_bind_fail++;
                    if (prim_dump_frame) {
                        char b[112];
                        snprintf(b, sizeof b, "[pd] FAIL op=%02x s=%d tpage=%04x clut=%04x u%d-%d v%d-%d xy=%d,%d", (unsigned)op, semi,
                                 t.tpage, t.clut, t.umin, t.umax, t.vmin, t.vmax, lo16(w[2]), hi16(w[2]));
                        nds_debug_puts(b);
                    }
                    ptr = next; continue;
                }
                switch (op) {
                case 0x24: /* POLY_FT3 */
                    GFX_BEGIN = GL_TRIANGLES;
                    GFX_COLOR = TC(w[1], raw_tex);
                    UV(w[3]); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    UV(w[5]); gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    UV(w[7]); gx_vtx(lo16(w[6]), hi16(w[6]), z);
                    GFX_END = 0;
                    break;
                case 0x2c: /* POLY_FT4 */
                quad_ft4:
                    GFX_BEGIN = GL_QUADS;
                    GFX_COLOR = TC(w[1], raw_tex);
                    UV(w[3]); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    UV(w[5]); gx_vtx_xy(w[4]);
                    UV(w[9]); gx_vtx_xy(w[8]);
                    UV(w[7]); gx_vtx_xy(w[6]);
                    break;
                case 0x34: /* POLY_GT3 */
                    GFX_BEGIN = GL_TRIANGLES;
                    GFX_COLOR = TC(w[1], raw_tex); UV(w[3]); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    GFX_COLOR = TC(w[4], raw_tex); UV(w[6]); gx_vtx(lo16(w[5]), hi16(w[5]), z);
                    GFX_COLOR = TC(w[7], raw_tex); UV(w[9]); gx_vtx(lo16(w[8]), hi16(w[8]), z);
                    GFX_END = 0;
                    break;
                case 0x3c: /* POLY_GT4 */
                    if (add_grid) { draw_gt4_add(w, z, &poly_id_ctr); break; }
                quad_gt4:
                    GFX_BEGIN = GL_QUADS;
                    GFX_COLOR = TC(w[1], raw_tex);  UV(w[3]);  gx_vtx(lo16(w[2]),  hi16(w[2]),  z);
                    GFX_COLOR = TC(w[4], raw_tex);  UV(w[6]);  gx_vtx_xy(w[5]);
                    GFX_COLOR = TC(w[10], raw_tex); UV(w[12]); gx_vtx_xy(w[11]);
                    GFX_COLOR = TC(w[7], raw_tex);  UV(w[9]);  gx_vtx_xy(w[8]);
                    break;
                default: /* SPRT, SPRT_8, SPRT_16 */
                    {
                        int16_t x0 = lo16(w[2]), y0 = hi16(w[2]);
                        int sw = (op == 0x64) ? lo16(w[4]) : ((op == 0x74) ? 8 : 16);
                        int sh = (op == 0x64) ? hi16(w[4]) : sw;
                        int u0 = uv_u(w[3]), v0 = uv_v(w[3]);
                        if (u0 + sw > 256) u0 = 0; /* matches the wrapped rect of prim_tex */
                        if (v0 + sh > 256) v0 = 0;
                        u0 -= cur_ubase;
                        v0 -= cur_vbase;
                        GFX_BEGIN = GL_QUADS;
                        GFX_COLOR = TC(w[1], raw_tex);
                        gx_uv(u0,      v0);      gx_vtx(x0,      y0,      z);
                        gx_uv(u0 + sw, v0);      gx_vtx(x0 + sw, y0,      z);
                        gx_uv(u0 + sw, v0 + sh); gx_vtx(x0 + sw, y0 + sh, z);
                        gx_uv(u0,      v0 + sh); gx_vtx(x0,      y0 + sh, z);
                        GFX_END = 0;
                    }
                    break;
                }
                z--; poly_count++;
            } else {
untex_draw:
                {
                int um;
                um = rgb_max(w[1]);
                if (op == 0x30) { um = rgb_max(w[3]) > um ? rgb_max(w[3]) : um; um = rgb_max(w[5]) > um ? rgb_max(w[5]) : um; }
                if (op == 0x38) { int k; for (k = 3; k <= 7; k += 2) if (rgb_max(w[k]) > um) um = rgb_max(w[k]); }
                switch (op) {
                case 0x20: /* POLY_F3 */
                    bind_untex(semi, (cur_tpage >> 5) & 3, um, &poly_id_ctr);
                    GFX_BEGIN = GL_TRIANGLES;
                    GFX_COLOR = UC(w[1]);
                    gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    gx_vtx(lo16(w[3]), hi16(w[3]), z);
                    gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x28: /* POLY_F4 */
                    bind_untex(semi, (cur_tpage >> 5) & 3, um, &poly_id_ctr);
                    GFX_BEGIN = GL_QUADS;
                    GFX_COLOR = UC(w[1]);
                    gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    gx_vtx(lo16(w[3]), hi16(w[3]), z);
                    gx_vtx(lo16(w[5]), hi16(w[5]), z);
                    gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x30: /* POLY_G3 */
                    bind_untex(semi, (cur_tpage >> 5) & 3, um, &poly_id_ctr);
                    GFX_BEGIN = GL_TRIANGLES;
                    GFX_COLOR = UC(w[1]); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    GFX_COLOR = UC(w[3]); gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    GFX_COLOR = UC(w[5]); gx_vtx(lo16(w[6]), hi16(w[6]), z);
                    GFX_END = 0;
                    z--; poly_count++;
                    break;
                case 0x38: /* POLY_G4 */
                    bind_untex(semi, (cur_tpage >> 5) & 3, um, &poly_id_ctr);
                    GFX_BEGIN = GL_QUADS;
                    GFX_COLOR = UC(w[1]); gx_vtx(lo16(w[2]), hi16(w[2]), z);
                    GFX_COLOR = UC(w[3]); gx_vtx(lo16(w[4]), hi16(w[4]), z);
                    GFX_COLOR = UC(w[7]); gx_vtx(lo16(w[8]), hi16(w[8]), z);
                    GFX_COLOR = UC(w[5]); gx_vtx(lo16(w[6]), hi16(w[6]), z);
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
                        bind_untex(semi, (cur_tpage >> 5) & 3, um, &poly_id_ctr);
                        GFX_BEGIN = GL_QUADS;
                        GFX_COLOR = UC(w[1]);
                        gx_vtx(x0,      y0,      z);
                        gx_vtx(x0 + tw, y0,      z);
                        gx_vtx(x0 + tw, y0 + th, z);
                        gx_vtx(x0,      y0 + th, z);
                        GFX_END = 0;
                        z--; poly_count++;
                    }
                    break;
                case 0x40: /* LINE_F2 */
                    {
                        int16_t x0 = lo16(w[2]), y0 = hi16(w[2]);
                        int16_t x1 = lo16(w[3]), y1 = hi16(w[3]);
                        bind_untex(semi, (cur_tpage >> 5) & 3, um, &poly_id_ctr);
                        GFX_BEGIN = GL_QUADS;
                        GFX_COLOR = UC(w[1]);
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
        }
        ptr = next;
    }

    frame_poly_last = poly_count;
    draw_ticks += (uint16_t)(NDS_TICKS() - draw_t0);
    if (n_tex_upq || n_pal_upq) {
        up_tex_i = up_pal_i = 0;
        up_tex_off = 0;
        slice_len = 0;
        up_bulk = frame_tex_repack ? 1 : 0; /* after a repack the screen is wrong anyway: no budget */
        gx_state = 1;
    } else {
        glFlush(GL_TRANS_MANUALSORT);
        gx_state = 2;
    }

    if (frame_num == 1 || frame_num == 10 || frame_num == 60 ||
        frame_num == 65 || frame_num == 70 || frame_num == 80 ||
        (frame_num % 300) == 0 || frame_tex_overflow || frame_pal_overflow || frame_tex_repack)
        frame_log(poly_count);
    frame_load_images = 0;
}
