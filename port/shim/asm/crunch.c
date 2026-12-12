/* port/shim/asm/crunch.c -- portable C replacement for recon/psxsrc/crunch.s (Climax CRUNCH.MIP).
 *
 * Bit-exact with the MIPS original (verified against an interpreter of the original assembly, see
 * port/shim/tests/crunch_oracle.py and test_crunch.c).
 *
 * FORMAT (everything little endian, a backward LZ77 with a bit stream stored in 32 bit words):
 *   packed = [ bit-stream words ... ][ checksum word ][ unpacked length word ]
 *   checksum = XOR of all bit-stream words.  The decoder starts at the END of the packed data, walks
 *   backwards word by word and fills the destination from its END towards its start.
 *   Bit stream: words are consumed LSB first; every word is followed (conceptually) by a sentinel, i.e.
 *   the reader keeps x=word>>1 with bit 31 forced to 1 after a refill and refills when x becomes 0.
 *   The last word written by the encoder is partial: its bits are topped with a single sentinel 1 bit.
 *   Tokens (bits listed in decode/read order, multi-bit fields MSB first):
 *     1 00 + off(9)     copy 3 bytes,   distance = off          (off < 0x200)
 *     1 01 + off(10)    copy 4 bytes                              (off < 0x400)
 *     1 10 + len(8) + off(12)  copy len+1 bytes (5..256 written by the encoder as len-1)  (off < 0x1000)
 *     0 1  + off(8)     copy 2 bytes                              (off < 0x100)
 *     0 0  + n(3)       n+1 literal bytes follow (8 bits each)    n = 0..7  (1..8 bytes)
 *     1 11 + n(8)       n+9 literal bytes follow                  (9..264 bytes)
 *   (a literal run token is read BEFORE its bytes; the bytes are stored last-byte-first).
 *   Distance d means: dest[p] = dest[p + d] while moving p downwards, i.e. bytes already produced.
 *
 * Entry points (C linkage):
 *   int  crunch(const unsigned char *src, unsigned char *dst, int srcLen, int windowSize)
 *        returns the number of bytes written to dst.  windowSize is the forward search window (0x800).
 *   int  decrunch(unsigned char *out, const unsigned char *packed, int packedLen)
 *        returns 0 if the checksum matches, -1 otherwise.
 *   NOTE: the original asm takes decrunch(a0 = output, a1 = packed, a2 = packed length).  The C++ side
 *   (source/msg.cpp CrunchComp::DoDecomp) declares `decrunch(Src, Dest, SrcLen)` and passes Src in a0,
 *   which is the opposite; the retail CrunchComp is never selected (GameMaps uses PakComp), so the
 *   discrepancy is latent.  We implement the asm's register meaning.
 */
#include <string.h>

static unsigned int rd32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static void wr32(unsigned char *p, unsigned int v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

/* ------------------------------------------------------------------------------------------------ */
/* encoder                                                                                          */
/* ------------------------------------------------------------------------------------------------ */

typedef struct {
    unsigned char *out;      /* $10: next word to write */
    unsigned int acc;        /* $2: bit accumulator, starts as the sentinel 1 */
    unsigned int xsum;       /* $7: XOR of all words written */
    unsigned int pending;    /* $25: pending literal count */
    const unsigned char *cur;     /* $8 */
    const unsigned char *end;     /* $9 */
    int window;              /* .L80010AC0 */
    int best_dist;           /* .L80010AC4 */
    int best_class;          /* .L80010AC8 */
} crunch_state;

/* offset limit, offset bits, extra length bits, control bit count, control value, per class (0,2,4,6) */
static const unsigned short cls_limit[4] = { 0x100, 0x200, 0x400, 0x1000 };
static const unsigned short cls_offbits[4] = { 8, 9, 10, 12 };
static const unsigned short cls_lenbits[4] = { 0, 0, 0, 8 };
static const unsigned short cls_ctlbits[4] = { 2, 3, 3, 3 };
static const unsigned short cls_ctlval[4] = { 1, 4, 5, 6 };

static void put_bits(crunch_state *s, unsigned int value, int n)
{
    while (n > 0) {
        int carry = (s->acc & 0x80000000u) != 0;
        s->acc <<= 1;
        if (value & 1)
            s->acc |= 1;
        value >>= 1;
        if (carry) {
            wr32(s->out, s->acc);
            s->out += 4;
            s->xsum ^= s->acc;
            s->acc = 1;
        }
        n--;
    }
}

static void flush_word(crunch_state *s)       /* func_80010A7C: always emits the partial word */
{
    wr32(s->out, s->acc);
    s->out += 4;
    s->xsum ^= s->acc;
    s->acc = 1;
}

static void flush_literals(crunch_state *s)   /* func_8001097C */
{
    unsigned int n = s->pending;
    if (n == 0)
        return;
    s->pending = 0;
    if (n < 9)
        put_bits(s, n - 1, 5);                 /* 0 0 + 3 bit count (pushed LSB first) */
    else
        put_bits(s, (n - 9) | 0x700u, 11);     /* 1 1 1 + 8 bit (count-9) */
}

/* func_800106D4: returns 1 if a literal was emitted, 0 if a match was. */
static int step(crunch_state *s)
{
    const unsigned char *limit = s->cur + s->window;
    const unsigned char *cand, *a, *b;
    int best = 1;
    unsigned c0, c1;

    if (!(limit < s->end))
        limit = s->end;
    cand = s->cur + 1;
    c0 = s->cur[0];
    c1 = s->cur[1];

    while (cand < limit) {
        unsigned x = *cand++;
        if (x != c0)
            continue;
        /* *cand (one past) may equal limit == end: one-byte over read, as in the original */
        if ((cand < s->end ? *cand : 0u) != c1) {
            continue;
        }
        /* found a two byte candidate: extend */
        cand--;
        a = s->cur;
        b = cand;
        for (;;) {
            unsigned ca = *a++;
            unsigned cb = *b++;
            if (ca != cb)
                break;
            if (!(b < limit))
                break;
        }
        {
            int len = (int)(a - s->cur) - 1;
            cand = b;
            if (best < len) {
                int dist = (int)(cand - s->cur) - len - 1;
                int cls;
                if (len > 4) {
                    cls = 6;
                    if (!(len < 257))
                        len = 256;
                } else {
                    cls = (len - 2) * 2;
                }
                if (dist < (int)cls_limit[cls >> 1]) {
                    best = len;
                    s->best_dist = dist;
                    s->best_class = cls;
                }
            }
        }
        /* loop re-tests cand < limit, matching `slt $13,$11 ; bnez .L80010714` */
    }

    if (best == 1) {
        put_bits(s, *s->cur, 8);
        s->cur++;
        return 1;
    }
    {
        int ci = s->best_class >> 1;
        flush_literals(s);
        put_bits(s, (unsigned)s->best_dist, cls_offbits[ci]);
        if (cls_lenbits[ci])
            put_bits(s, (unsigned)(best - 1), cls_lenbits[ci]);
        put_bits(s, cls_ctlval[ci], cls_ctlbits[ci]);
        s->cur += best;
    }
    return 0;
}

int crunch(const unsigned char *src, unsigned char *dst, int srcLen, int windowSize)
{
    crunch_state s;

    s.out = dst;
    s.acc = 1;
    s.xsum = 0;
    s.pending = 0;
    s.cur = src;
    s.end = src + srcLen;
    s.window = windowSize;
    s.best_dist = 0;
    s.best_class = 0;

    do {
        if (step(&s)) {
            s.pending++;
            if (s.pending == 264)
                flush_literals(&s);
        }
    } while (s.cur < s.end);
    flush_literals(&s);
    flush_word(&s);
    wr32(s.out, s.xsum);
    s.out += 4;
    wr32(s.out, (unsigned)(s.end - src));
    s.out += 4;
    return (int)(s.out - dst);
}

/* ------------------------------------------------------------------------------------------------ */
/* decoder                                                                                          */
/* ------------------------------------------------------------------------------------------------ */

typedef struct {
    const unsigned char *rp;   /* $8: word read pointer (moves down) */
    const unsigned char *lo;   /* start of packed data (guard) */
    unsigned int x;            /* $24: current bit word */
    unsigned int next;         /* $26: look-ahead word */
    unsigned int chk;          /* $5: running XOR */
} dstate;

static unsigned int next_word(dstate *d)
{
    unsigned int w = 0;
    if (d->rp - 4 >= d->lo) {   /* the original reads below the buffer here and ignores it */
        d->rp -= 4;
        w = rd32(d->rp);
    }
    return w;
}

static int get_bit(dstate *d)
{
    int bit = (int)(d->x & 1);
    d->x >>= 1;
    if (d->x == 0) {
        unsigned int w = d->next;      /* func_80010D14 */
        d->next = next_word(d);
        d->chk ^= w;
        bit = (int)(w & 1);
        d->x = (w >> 1) | 0x80000000u;
    }
    return bit;
}

static unsigned int get_bits(dstate *d, int n)    /* func_80010D48 */
{
    unsigned int v = 0;
    while (n-- > 0)
        v = (v << 1) | (unsigned)get_bit(d);
    return v;
}

int decrunch(unsigned char *out, const unsigned char *packed, int packedLen)
{
    dstate d;
    unsigned char *wp;
    unsigned int total;

    d.lo = packed;
    d.rp = packed + packedLen;
    total = next_word(&d);
    wp = out + total;
    d.chk = next_word(&d);
    d.x = next_word(&d);
    d.next = next_word(&d);
    d.chk ^= d.x;

    do {
        unsigned int len;     /* bytes - 1 for matches, count for literal runs */
        unsigned int offbits;
        int literal = 0;

        if (get_bit(&d)) {
            unsigned int n = get_bits(&d, 2);
            if (n < 2) {
                offbits = 9 + n;
                len = n + 2;
            } else if (n == 3) {
                len = get_bits(&d, 8) + 8 + 1;      /* run of len literals */
                literal = 1;
                offbits = 0;
            } else {
                len = get_bits(&d, 8);
                offbits = 12;
            }
        } else if (get_bit(&d)) {
            offbits = 8;
            len = 1;
        } else {
            len = get_bits(&d, 3) + 1;
            literal = 1;
            offbits = 0;
        }

        if (literal) {
            while (len--)
                *--wp = (unsigned char)get_bits(&d, 8);
        } else {
            unsigned int off = get_bits(&d, (int)offbits);
            const unsigned char *sp = wp + off;
            len += 1;
            while (len--)
                *--wp = *--sp;
        }
    } while (out < wp);

    return d.chk == 0 ? 0 : -1;
}
