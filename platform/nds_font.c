/* platform/nds_font.c -- crisp 1:1 native-resolution pixel font for 256x192 (NDS) preview.
 *
 * Replaces MediumFont's 320x240 glyphs (which drop 1 in 5 strokes under 0.8x nearest-neighbor
 * downscaling) with an outlined 5x7 bitmap font packed into 8x12 4bpp cells in unused VRAM
 * (x = 448..639, y = 240..251, CLUT at 448, 252) and drawn at 10x15 PS1 units (exact 8x12
 * DS pixels at 0.8x).
 */
#include <stdint.h>
#include <string.h>
#include <libgte.h>
#include <libgpu.h>

int port_nds_font = 0;

/* 5x7 bitmap font for ASCII 0x20..0x5F (64 glyphs), 7 rows per glyph, bit 4 = leftmost pixel.
 * Narrow glyphs (I, 1, !, ', ,, ., :, ;) are left-aligned in bits 4..2 so their 1px outline
 * stays within the narrower advance width. */
static const uint8_t k_font5x7[64][7] = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, /* 0x20 ' ' */
    {0x08, 0x08, 0x08, 0x08, 0x08, 0x00, 0x08}, /* 0x21 '!' */
    {0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00}, /* 0x22 '"' */
    {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}, /* 0x23 '#' */
    {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04}, /* 0x24 '$' */
    {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}, /* 0x25 '%' */
    {0x08, 0x14, 0x14, 0x08, 0x15, 0x12, 0x0D}, /* 0x26 '&' */
    {0x08, 0x08, 0x10, 0x00, 0x00, 0x00, 0x00}, /* 0x27 '\'' */
    {0x04, 0x08, 0x10, 0x10, 0x10, 0x08, 0x04}, /* 0x28 '(' */
    {0x10, 0x08, 0x04, 0x04, 0x04, 0x08, 0x10}, /* 0x29 ')' */
    {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00}, /* 0x2A '*' */
    {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}, /* 0x2B '+' */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x10}, /* 0x2C ',' */
    {0x00, 0x00, 0x00, 0x1C, 0x00, 0x00, 0x00}, /* 0x2D '-' */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08}, /* 0x2E '.' */
    {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10}, /* 0x2F '/' */
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, /* 0x30 '0' */
    {0x08, 0x18, 0x08, 0x08, 0x08, 0x08, 0x1C}, /* 0x31 '1' */
    {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}, /* 0x32 '2' */
    {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}, /* 0x33 '3' */
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, /* 0x34 '4' */
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}, /* 0x35 '5' */
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, /* 0x36 '6' */
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, /* 0x37 '7' */
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, /* 0x38 '8' */
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}, /* 0x39 '9' */
    {0x00, 0x00, 0x08, 0x00, 0x00, 0x08, 0x00}, /* 0x3A ':' */
    {0x00, 0x00, 0x08, 0x00, 0x00, 0x08, 0x10}, /* 0x3B ';' */
    {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}, /* 0x3C '<' */
    {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}, /* 0x3D '=' */
    {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}, /* 0x3E '>' */
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}, /* 0x3F '?' */
    {0x0E, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0E}, /* 0x40 '@' */
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, /* 0x41 'A' */
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}, /* 0x42 'B' */
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, /* 0x43 'C' */
    {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}, /* 0x44 'D' */
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, /* 0x45 'E' */
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}, /* 0x46 'F' */
    {0x0E, 0x11, 0x10, 0x13, 0x11, 0x11, 0x0F}, /* 0x47 'G' */
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, /* 0x48 'H' */
    {0x1C, 0x08, 0x08, 0x08, 0x08, 0x08, 0x1C}, /* 0x49 'I' */
    {0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C}, /* 0x4A 'J' */
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}, /* 0x4B 'K' */
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}, /* 0x4C 'L' */
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, /* 0x4D 'M' */
    {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}, /* 0x4E 'N' */
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, /* 0x4F 'O' */
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}, /* 0x50 'P' */
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}, /* 0x51 'Q' */
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}, /* 0x52 'R' */
    {0x0E, 0x11, 0x10, 0x0E, 0x01, 0x11, 0x0E}, /* 0x53 'S' */
    {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, /* 0x54 'T' */
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, /* 0x55 'U' */
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}, /* 0x56 'V' */
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}, /* 0x57 'W' */
    {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}, /* 0x58 'X' */
    {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}, /* 0x59 'Y' */
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}, /* 0x5A 'Z' */
    {0x1C, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1C}, /* 0x5B '[' */
    {0x10, 0x10, 0x08, 0x04, 0x02, 0x01, 0x01}, /* 0x5C '\' */
    {0x1C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x1C}, /* 0x5D ']' */
    {0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00}, /* 0x5E '^' */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}, /* 0x5F '_' */
};

static int s_uploaded = 0;

static void nds_font_ensure_uploaded(void)
{
    if (s_uploaded)
        return;
    s_uploaded = 1;

    /* CLUT: 0 = transparent, 1 = opaque dark outline, 2 = bright face, 3 = lower bevel,
     * 4..11 = ABXY button badge shades (A red, B yellow, X blue, Y green) */
    uint16_t clut[16];
    memset(clut, 0, sizeof(clut));
    clut[0] = 0x0000;
    clut[1] = 0x0421;
    clut[2] = 0x7FFF;
    clut[3] = 0x5AD6;
    clut[4] = 0x1092;  clut[5] = 0x211C;  /* A: red */
    clut[6] = 0x0E14;  clut[7] = 0x1B1E;  /* B: yellow/gold */
    clut[8] = 0x5144;  clut[9] = 0x7A48;  /* X: blue */
    clut[10] = 0x1A04; clut[11] = 0x2B48; /* Y: green */

    RECT16 cr = { 448, 252, 16, 1 };
    LoadImage(&cr, (u_long *)clut);

    /* Three tpage strips at y = 240: 24 + 24 + 16 glyphs, each 8x12 4bpp (2 halfwords wide). */
    static const int strip_x[3] = { 448, 512, 576 };
    static const int strip_count[3] = { 24, 24, 16 };
    static const int strip_base[3] = { 0, 24, 48 };

    for (int s = 0; s < 3; s++) {
        int count = strip_count[s];
        int base = strip_base[s];
        int hw_w = count * 2; /* 8 texels / 4 texels-per-halfword */
        uint16_t buf[24 * 2 * 12];
        memset(buf, 0, sizeof(buf));

        for (int g = 0; g < count; g++) {
            uint8_t cell[12][8];
            memset(cell, 0, sizeof(cell));
            const uint8_t *rows = k_font5x7[base + g];

            /* Place 5x7 glyph at cols 1..5, rows 1..7 */
            for (int r = 0; r < 7; r++) {
                uint8_t bits = rows[r];
                for (int c = 0; c < 5; c++) {
                    if (bits & (0x10 >> c))
                        cell[1 + r][1 + c] = (r >= 5) ? 3 : 2;
                }
            }
            /* 8-neighbor dark outline */
            for (int y = 0; y < 12; y++) {
                for (int x = 0; x < 8; x++) {
                    if (cell[y][x] != 0)
                        continue;
                    int hit = 0;
                    for (int dy = -1; dy <= 1 && !hit; dy++) {
                        for (int dx = -1; dx <= 1 && !hit; dx++) {
                            int ny = y + dy, nx = x + dx;
                            if (ny >= 0 && ny < 12 && nx >= 0 && nx < 8) {
                                if (cell[ny][nx] >= 2)
                                    hit = 1;
                            }
                        }
                    }
                    if (hit)
                        cell[y][x] = 1;
                }
            }
            /* Pack 8x12 4bpp cell (little-endian nibbles: low nibble = even x) into strip buffer */
            for (int y = 0; y < 12; y++) {
                int row_off = y * hw_w + g * 2;
                buf[row_off + 0] = (uint16_t)(cell[y][0] | (cell[y][1] << 4) | (cell[y][2] << 8) | (cell[y][3] << 12));
                buf[row_off + 1] = (uint16_t)(cell[y][4] | (cell[y][5] << 4) | (cell[y][6] << 8) | (cell[y][7] << 12));
            }
        }

        RECT16 tr = { (short)strip_x[s], 240, (short)hw_w, 12 };
        LoadImage(&tr, (u_long *)buf);
    }

    /* Four 12x12 4bpp ABXY button badges at (608, 240), tpage (576, 0), u = 128 + idx * 12 */
    static const uint8_t k_btn3x5[4][5] = {
        { 0x2, 0x5, 0x7, 0x5, 0x5 }, /* A */
        { 0x6, 0x5, 0x6, 0x5, 0x6 }, /* B */
        { 0x5, 0x5, 0x2, 0x5, 0x5 }, /* X */
        { 0x5, 0x5, 0x2, 0x2, 0x2 }, /* Y */
    };
    uint16_t bbuf[4 * 3 * 12];
    memset(bbuf, 0, sizeof(bbuf));
    for (int bi = 0; bi < 4; bi++) {
        uint8_t dark = (uint8_t)(4 + bi * 2);
        uint8_t lit  = (uint8_t)(5 + bi * 2);
        for (int y = 0; y < 12; y++) {
            uint8_t row[12];
            memset(row, 0, sizeof(row));
            for (int x = 0; x < 12; x++) {
                int dx = x * 2 - 11; /* 2*dist from center (5.5, 5.0) */
                int dy = y * 2 - 10;
                int d2 = dx * dx + dy * dy;
                if (d2 <= 85) { /* clean 10x10 round badge with no 1px nubs */
                    if (d2 >= 52)
                        row[x] = 1; /* 1px dark outline */
                    else if (dy >= 3 || dx >= 4)
                        row[x] = dark; /* bottom-right shading */
                    else
                        row[x] = lit;
                }
            }
            if (y >= 3 && y < 8) {
                uint8_t bits = k_btn3x5[bi][y - 3];
                for (int c = 0; c < 3; c++) {
                    if (bits & (4 >> c))
                        row[4 + c] = 2; /* bright white letter */
                }
            }
            int off = y * (4 * 3) + bi * 3;
            bbuf[off + 0] = (uint16_t)(row[0] | (row[1] << 4) | (row[2] << 8) | (row[3] << 12));
            bbuf[off + 1] = (uint16_t)(row[4] | (row[5] << 4) | (row[6] << 8) | (row[7] << 12));
            bbuf[off + 2] = (uint16_t)(row[8] | (row[9] << 4) | (row[10] << 8) | (row[11] << 12));
        }
    }
    RECT16 br = { 608, 240, 12, 12 };
    LoadImage(&br, (u_long *)bbuf);
    DrawSync(0);
}

int nds_font_handles(unsigned char c)
{
    if (c >= 'a' && c <= 'z')
        return 1;
    return (c >= 0x20 && c <= 0x5F) ? 1 : 0;
}

int nds_font_char_width(unsigned char c)
{
    if (c >= 'a' && c <= 'z')
        c -= ('a' - 'A');
    switch (c) {
    case ' ':
        return 4;
    case 'I':
    case '1':
    case '!':
    case '.':
    case ',':
    case ':':
    case ';':
    case '\'':
        return 5;
    case '(':
    case ')':
    case '[':
    case ']':
    case '-':
        return 6;
    case 'M':
    case 'W':
    case '%':
    case '#':
    case '@':
        return 9;
    default:
        return 8;
    }
}

void nds_font_fill_ft4(POLY_FT4 *ft4, int Cx, int Cy, unsigned char c, unsigned char R, unsigned char G, unsigned char B)
{
    nds_font_ensure_uploaded();

    if (c >= 'a' && c <= 'z')
        c -= ('a' - 'A');
    int idx = (int)c - 0x20;
    if (idx < 0 || idx >= 64)
        idx = 0;

    int tpx, u;
    if (idx < 24) {
        tpx = 448;
        u = idx * 8;
    } else if (idx < 48) {
        tpx = 512;
        u = (idx - 24) * 8;
    } else {
        tpx = 576;
        u = (idx - 48) * 8;
    }

    setPolyFT4(ft4);
    setSemiTrans(ft4, 0);
    setShadeTex(ft4, 0);
    ft4->r0 = R;
    ft4->g0 = G;
    ft4->b0 = B;
    ft4->tpage = getTPage(0, 0, tpx, 0);
    ft4->clut = getClut(448, 252);
    setUVWH(ft4, (u_char)u, 240, 8, 12);
    /* 10x15 PS1 units = exact 8x12 DS pixels at 0.8x (256x192 / 320x240) */
    setXYWH(ft4, (short)(Cx - 1), (short)(Cy - 10), 10, 15);
}

int nds_btn_handles(unsigned char c)
{
    return (c == 0x5F || c == 0x24 || c == 0x3E || c == 0x3C) ? 1 : 0;
}

int nds_btn_width(unsigned char c)
{
    (void)c;
    return 13;
}

void nds_btn_fill_ft4(POLY_FT4 *ft4, int Cx, int Cy, unsigned char c)
{
    nds_font_ensure_uploaded();
    /* The game's help strings show Triangle where Cross goes back (mask 0x100, DS B) and Cross where Triangle
     * uses an item (mask 0x200, DS X), so those two badges follow what the button does. CTRL.CPP get_key_pad
     * swaps its glyphs to match. */
    int idx = 0; /* 0x5F = Circle -> A */
    if (c == 0x24) idx = 2;      /* "use" -> X */
    else if (c == 0x3E) idx = 1; /* "back" -> B */
    else if (c == 0x3C) idx = 3; /* Square -> Y */

    setPolyFT4(ft4);
    setSemiTrans(ft4, 0);
    setShadeTex(ft4, 0);
    ft4->r0 = 0x80;
    ft4->g0 = 0x80;
    ft4->b0 = 0x80;
    ft4->tpage = getTPage(0, 0, 576, 0);
    ft4->clut = getClut(448, 252);
    setUVWH(ft4, (u_char)(128 + idx * 12), 240, 12, 12);
    setXYWH(ft4, (short)Cx, (short)(Cy - 12), 15, 15);
}
