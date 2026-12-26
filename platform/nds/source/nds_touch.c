/* Lower screen touch panel (M3).
 *
 * The DS has no L2/R2, and the PS1 game opens the inventory, character sheet, spell book, quest log, automap
 * and belt with a held "combo" button (R2 in the advanced layout) plus a second button, or not at all from the
 * pad in the beginner layout. Each panel button runs the game's own action function (txt_actions in CTRL.CPP),
 * from the game pad task as a button would (GamePadTask in GAMEPAD.CPP takes the request), so it works in any
 * layout. L2 and R2 are also there as plain buttons that are held while touched. "Log" swaps to the text console (boot log, hang and crash reports) and a tap swaps back.
 *
 * Drawing: a second 4bpp background on the sub engine (BG1) next to the console (BG0) in VRAM H. Buttons are
 * drawn once as small pictures with the console's own font, turned into tiles from tile 128 on; a pressed or
 * unavailable button only changes the palette bank of its map cells. */
#include <nds.h>
#include <string.h>

struct key_assign { int txt; int pad_val; void (*func)(void); int combo_val; };
extern struct key_assign txt_actions[20];   /* CTRL.CPP; [4] is the combo button */

#define MAP_BASE 13
#define TILE_FIRST 128
#define CELL_W 10
#define CELL_H 5
#define PAL_NORMAL 1
#define PAL_PRESSED 2
#define PAL_OFF 3
#define PAL_TITLE 4

enum { K_ACTION, K_RAW, K_LOG };
typedef struct { const char *l1, *l2; int kind; int arg; } Btn;
static const Btn btns[12] = {
    { "Inventory", 0, K_ACTION, 16 },  { "Character", 0, K_ACTION, 17 }, { "Spell", "book", K_ACTION, 18 },
    { "Quest", "log", K_ACTION, 19 },  { "Automap", 0, K_ACTION, 11 },   { "Belt", 0, K_ACTION, 15 },
    { "Quick", "spell", K_ACTION, 9 }, { "Health", "potion", K_ACTION, 12 }, { "Mana", "potion", K_ACTION, 13 },
    { "L2", 0, K_RAW, 1 << 0 },        { "R2", 0, K_RAW, 1 << 1 },        { "Log", 0, K_LOG, 0 },
};
#define NBTN 12

static int panel_on, pressed = -1, console_on;
static volatile int pending = -1;
static uint16_t hold_raw;
static uint8_t btn_pal[NBTN];

static volatile uint16_t *map(void) { return (volatile uint16_t *)(0x06200000 + MAP_BASE * 2048); }
static volatile uint16_t *tiles(void) { return (volatile uint16_t *)0x06200000; }

static int action_ok(int i) { return txt_actions[i].func != 0; }
#ifdef DIABLO_PORT_DEV
extern int port_dev_god, port_dev_dmg;   /* GAMEPAD.CPP */
static int title_tile, dev_shown;
static void title_draw(const char *s);
#endif

/* GamePadTask: the action tapped since the last call, or -1. */
int nds_touch_take(void)
{
    int a = pending;
    pending = -1;
    return a;
}

/* ---------------------------------------------------------------------------------------------- drawing */
/* Console font: glyph c is tile c - 32 at tile base 0, set pixels have colour 15. */
static int glyph_px(int c, int x, int y)
{
    volatile uint16_t *t = tiles() + (c - 32) * 16 + y * 2 + (x >> 2);
    return ((*t >> ((x & 3) * 4)) & 15) == 15;
}

static void glyph_span(int c, int *x0, int *x1)
{
    int x, y;
    *x0 = 8; *x1 = -1;
    for (x = 0; x < 8; x++)
        for (y = 0; y < 8; y++)
            if (glyph_px(c, x, y)) { if (x < *x0) *x0 = x; if (x > *x1) *x1 = x; }
}

static int text_width(const char *s)
{
    int w = 0, a, b;
    for (; *s; s++) {
        if (*s == ' ') { w += 3; continue; }
        glyph_span((unsigned char)*s, &a, &b);
        w += (b >= a ? b - a + 1 : 3) + 1;
    }
    return w > 0 ? w - 1 : 0;
}

static void text_draw(uint8_t *pix, int pw, int ph, int x, int y, const char *s)
{
    int a, b, gx, gy;
    for (; *s; s++) {
        if (*s == ' ') { x += 3; continue; }
        glyph_span((unsigned char)*s, &a, &b);
        if (b < a) { x += 4; continue; }
        for (gy = 0; gy < 8; gy++)
            for (gx = a; gx <= b; gx++)
                if (glyph_px((unsigned char)*s, gx, gy)) {
                    int px = x + gx - a, py = y + gy;
                    if (px + 1 < pw && py + 1 < ph && pix[(py + 1) * pw + px + 1] != 3) pix[(py + 1) * pw + px + 1] = 4;
                    if (px < pw && py < ph) pix[py * pw + px] = 3;
                }
        x += b - a + 2;
    }
}

/* pix (w x h pixels, multiples of 8) to tiles from *next on; map cells at (cx, cy). */
static void blit(const uint8_t *pix, int w, int h, int cx, int cy, int *next, int pal)
{
    int tx, ty, y, x;
    for (ty = 0; ty < h / 8; ty++)
        for (tx = 0; tx < w / 8; tx++) {
            volatile uint16_t *t = tiles() + *next * 16;
            for (y = 0; y < 8; y++)
                for (x = 0; x < 8; x += 4) {
                    const uint8_t *p = pix + (ty * 8 + y) * w + tx * 8 + x;
                    t[y * 2 + x / 4] = (uint16_t)(p[0] | p[1] << 4 | p[2] << 8 | p[3] << 12);
                }
            map()[(cy + ty) * 32 + cx + tx] = (uint16_t)(*next | pal << 12);
            (*next)++;
        }
}

static void btn_cell(int i, int *cx, int *cy) { *cx = (i % 3) * (CELL_W + 1); *cy = 1 + (i / 3) * (CELL_H + 1); }

static void btn_set_pal(int i, int pal)
{
    int cx, cy, x, y;
    if (btn_pal[i] == pal) return;
    btn_pal[i] = (uint8_t)pal;
    btn_cell(i, &cx, &cy);
    for (y = 0; y < CELL_H; y++)
        for (x = 0; x < CELL_W; x++) {
            volatile uint16_t *m = &map()[(cy + y) * 32 + cx + x];
            *m = (uint16_t)((*m & 0x0fff) | pal << 12);
        }
}

static void set_color(int bank, uint16_t fill, uint16_t border, uint16_t text, uint16_t shadow)
{
    BG_PALETTE_SUB[bank * 16 + 1] = fill;
    BG_PALETTE_SUB[bank * 16 + 2] = border;
    BG_PALETTE_SUB[bank * 16 + 3] = text;
    BG_PALETTE_SUB[bank * 16 + 4] = shadow;
}

#ifdef DIABLO_PORT_DEV
static void title_draw(const char *s)
{
    static uint8_t t[256 * 8];
    int i, next = title_tile;
    memset(t, 0, sizeof t);
    text_draw(t, 256, 8, 4, 0, s);
    for (i = 0; i < 256 * 8; i++) if (t[i] == 4) t[i] = 0;
    blit(t, 256, 8, 0, 0, &next, PAL_TITLE);
}
#endif

void nds_touch_init(void)
{
    enum { W = CELL_W * 8, H = CELL_H * 8 };
    uint8_t pix[W * H];
#ifndef DIABLO_PORT_DEV
    uint8_t title[256 * 8];
#endif
    int next = TILE_FIRST, i, x, y;

    for (i = 0; i < 32 * 24; i++) map()[i] = 0;
    set_color(PAL_NORMAL, RGB15(7, 2, 1), RGB15(21, 15, 6), RGB15(30, 27, 19), RGB15(1, 0, 0));
    set_color(PAL_PRESSED, RGB15(16, 6, 2), RGB15(31, 25, 11), RGB15(31, 31, 26), RGB15(3, 1, 0));
    set_color(PAL_OFF, RGB15(4, 3, 3), RGB15(9, 8, 8), RGB15(13, 12, 12), RGB15(1, 1, 1));
    set_color(PAL_TITLE, RGB15(2, 1, 1), RGB15(2, 1, 1), RGB15(21, 15, 6), RGB15(2, 1, 1));
    BG_PALETTE_SUB[0] = RGB15(2, 1, 1);

    for (i = 0; i < NBTN; i++) {
        int cx, cy, l1w, l2w;
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++) {
                int edge = x == 0 || y == 0 || x == W - 1 || y == H - 1;
                int corner = (x < 2 || x > W - 3) && (y < 2 || y > H - 3);
                int round = (x == 0 || x == W - 1) && (y == 0 || y == H - 1);
                pix[y * W + x] = round ? 0 : (edge || (corner && (x == 1 || x == W - 2) && (y == 1 || y == H - 2))) ? 2 : 1;
            }
        l1w = text_width(btns[i].l1);
        if (btns[i].l2) {
            l2w = text_width(btns[i].l2);
            text_draw(pix, W, H, (W - l1w) / 2, H / 2 - 9, btns[i].l1);
            text_draw(pix, W, H, (W - l2w) / 2, H / 2 + 1, btns[i].l2);
        } else {
            text_draw(pix, W, H, (W - l1w) / 2, (H - 8) / 2, btns[i].l1);
        }
        btn_cell(i, &cx, &cy);
        blit(pix, W, H, cx, cy, &next, PAL_NORMAL);
        btn_pal[i] = PAL_NORMAL;
    }
#ifdef DIABLO_PORT_DEV
    title_tile = next;
    title_draw("DEV  God off  Kill off  (Select+A, B)");
    next += 32;
#else
    memset(title, 0, sizeof title);
    text_draw(title, 256, 8, 4, 0, "DIABLO");
    for (i = 0; i < 256 * 8; i++) if (title[i] == 4) title[i] = 0;
    blit(title, 256, 8, 0, 0, &next, PAL_TITLE);
#endif

    REG_BG1CNT_SUB = BG_32x32 | BG_COLOR_16 | BG_MAP_BASE(MAP_BASE) | BG_TILE_BASE(0) | BG_PRIORITY(0);
    panel_on = 1;
    console_on = 0;
    REG_DISPCNT_SUB = (REG_DISPCNT_SUB & ~DISPLAY_BG0_ACTIVE) | DISPLAY_BG1_ACTIVE;
}

/* Hang and crash reports print on the console: make it visible. */
void nds_touch_show_console(void)
{
    console_on = 1;
    REG_DISPCNT_SUB = (REG_DISPCNT_SUB & ~DISPLAY_BG1_ACTIVE) | DISPLAY_BG0_ACTIVE;
}

static void show_panel(void)
{
    console_on = 0;
    REG_DISPCNT_SUB = (REG_DISPCNT_SUB & ~DISPLAY_BG0_ACTIVE) | DISPLAY_BG1_ACTIVE;
}

/* ---------------------------------------------------------------------------------------------- input */
static int hit(int px, int py)
{
    int i, cx, cy;
    for (i = 0; i < NBTN; i++) {
        btn_cell(i, &cx, &cy);
        if (px >= cx * 8 && px < (cx + CELL_W) * 8 && py >= cy * 8 && py < (cy + CELL_H) * 8) return i;
    }
    return -1;
}

/* Called once a frame from nds_platform_pad_bits with keysHeld(); returns raw PS1 pad bits to add. */
uint16_t nds_touch_pad(uint32_t keys)
{
    static int was_down, refresh;
    uint16_t out = 0;
    int down = (keys & KEY_TOUCH) != 0, i;

    if (!panel_on) return 0;
#ifdef DIABLO_PORT_DEV
    if ((port_dev_god | port_dev_dmg << 1) != dev_shown) {
        static const char *const state[4] = {
            "DEV  God off  Kill off  (Select+A, B)", "DEV  God ON  Kill off  (Select+A, B)",
            "DEV  God off  Kill ON  (Select+A, B)",  "DEV  God ON  Kill ON  (Select+A, B)" };
        dev_shown = port_dev_god | port_dev_dmg << 1;
        title_draw(state[dev_shown]);
    }
#endif
    if (++refresh >= 30) {   /* the player can remap buttons in the options */
        refresh = 0;
        for (i = 0; i < NBTN; i++)
            if (btns[i].kind == K_ACTION && i != pressed) btn_set_pal(i, action_ok(btns[i].arg) ? PAL_NORMAL : PAL_OFF);
    }

    if (down && !was_down) {
        touchPosition tp;
        touchRead(&tp);
        if (console_on) {
            show_panel();
        } else if ((pressed = hit(tp.px, tp.py)) >= 0) {
            const Btn *b = &btns[pressed];
            btn_set_pal(pressed, PAL_PRESSED);
            if (b->kind == K_ACTION && action_ok(b->arg)) pending = b->arg;
            else if (b->kind == K_RAW) hold_raw = (uint16_t)b->arg;
            else if (b->kind == K_LOG) nds_touch_show_console();
        }
    } else if (!down && was_down) {
        if (pressed >= 0) {
            btn_set_pal(pressed, btns[pressed].kind == K_ACTION && !action_ok(btns[pressed].arg) ? PAL_OFF : PAL_NORMAL);
            pressed = -1;
        }
        hold_raw = 0;
    }
    was_down = down;

    return out | hold_raw;
}
