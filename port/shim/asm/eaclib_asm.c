/* port/shim/asm/eaclib_asm.c -- C replacements for the EA library hand assembly in recon/eaclib (.s files):
 *   blkfill.s  blockclear / blockfill      blkmov.s  blockmove      crc.s  crc16
 *   getm.s     getm / geti                 print.s   debugprint / print / printxy
 *   nullfunc.s the return-zero stubs
 * The functions are plain C with the same observable behaviour as the MIPS (only the order of the
 * stores differs, which is unobservable except for overlapping blockmove, handled as memmove). */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* blockfill(address, count, byte): fill count bytes. blockclear(address, count): same with 0.
 * The byte is masked to 8 bits.  count <= 0 writes nothing.  (Original quirk NOT reproduced: for count == 0
 * the MIPS code still stores one byte, because its first `sb` sits in the delay slot of the `bltz` that
 * is meant to skip the loop.) */
void blockfill(void *address, int count, int value)
{
    if (count > 0)
        memset(address, value & 255, (size_t)count);
}

void blockclear(void *address, int count)
{
    if (count > 0)
        memset(address, 0, (size_t)count);
}

/* blockmove(src, dst, count): overlap safe copy (note the SOURCE-FIRST argument order). */
void blockmove(const void *src, void *dst, int count)
{
    if (count > 0)
        memmove(dst, src, (size_t)count);
}

/* crc16(address, length): CRC-16/ARC (reflected polynomial 0xA001) with the odd initial value 0xFBEA
 * (low byte 234, high byte 251).  Returns lo | hi << 8.  The two 256 byte halves of the table are the
 * low and high bytes of the usual 16 bit table. */
static const unsigned char crc_table[512] = {
#include "crc16_table.inc"
};

int crc16(const unsigned char *address, int length)
{
    unsigned lo = 234, hi = 251;
    while (length-- > 0) {
        unsigned idx = (*address++ ^ lo) & 0xFF;
        lo = crc_table[idx] ^ hi;
        hi = crc_table[256 + idx];
    }
    return (int)(lo | (hi << 8));
}

/* getm(p, n): big endian read of n bytes (n <= 1 -> 1 byte, n == 2, 3, n >= 4 -> 4 bytes). */
unsigned int getm(const unsigned char *p, int n)
{
    if (n >= 4)
        return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) | ((unsigned)p[2] << 8) | p[3];
    if (n == 3)
        return ((unsigned)p[0] << 16) | ((unsigned)p[1] << 8) | p[2];
    if (n == 2)
        return ((unsigned)p[0] << 8) | p[1];
    return p[0];
}

/* geti(p, n): little endian read of n bytes. The original loads the (unaligned) word and shifts it left
 * then right by (32 - 8n) & 31, so n = 1..3 return that many bytes while n = 0 and n = 4 return the full
 * word (shift of 0), and n = 5 returns one byte, etc.  Only the bytes that survive the shift are read. */
unsigned int geti(const unsigned char *p, int n)
{
    unsigned sh = (32u - ((unsigned)n << 3)) & 31u;
    unsigned nb = 4u - sh / 8u;
    unsigned int w = 0;
    unsigned i;
    for (i = 0; i < nb; i++)
        w |= (unsigned)p[i] << (8 * i);
    return w;                       /* (w << sh) >> sh == w, the upper bytes were never read */
}

/* print.s: `debugprint` gate (sdata word, initial 3) and print(fmt, ...) which forwards to printf when
 * debugprint >= 2.  printxy(x, y, fmt, ...) drops x and y and forwards to print. */
int debugprint = 3;

void print(const char *fmt, ...)
{
    if (debugprint >= 2) {
        va_list ap;
        va_start(ap, fmt);
        vprintf(fmt, ap);
        va_end(ap);
    }
}

void printxy(int x, int y, const char *fmt, ...)
{
    (void)x;
    (void)y;
    if (debugprint >= 2) {
        va_list ap;
        va_start(ap, fmt);
        vprintf(fmt, ap);
        va_end(ap);
    }
}

/* nullfunc.s: one `return 0` body exported under many names. fopen/fclose/fprintf are intentionally NOT
 * redefined (host libc provides them; the originals only existed as dead stubs, nothing in recon calls
 * them).  The remaining names are provided as distinct functions that return 0. */
#define NULLFN(name) int name() { return 0; }
/* nullfunction is stored in `void (*)(void)` function pointers (eaclib/vars.c) -> must be void (void) */
void nullfunction(void) { }
NULLFN(alertbox)
NULLFN(bitline)
NULLFN(detectcpu)
NULLFN(findfirst)
NULLFN(findnext)
NULLFN(hideprint)
NULLFN(initinversetable)
NULLFN(interpretsub)
NULLFN(nullfunctionz)
NULLFN(nullwindow)
NULLFN(openmainwindow)
NULLFN(printattribute)
NULLFN(printbyte)
NULLFN(printbytexy)
NULLFN(printchar)
NULLFN(printcharxy)
NULLFN(printclear)
NULLFN(printscroll)
NULLFN(purgekey)
NULLFN(scancode)
NULLFN(scrollline)
NULLFN(setbitline)
NULLFN(showprint)
NULLFN(transbitline)
