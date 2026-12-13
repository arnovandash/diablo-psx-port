/* Native test for the virtual CD layout: reads the staged disc only through vcd_read_sector (the same path the
 * game's eaclib uses), parses the ISO9660 root directory exactly like cdromdirectoryentry, and checks
 *  - every directory entry has an index entry with identical LBA and size, no extents overlap,
 *  - every staged file reads back byte-identical (whole file) through the disc image,
 *  - every LUMP.DIR member (offset,size) of the Japanese LUMP.BIN reads back identical to the source file.
 * build/run: platform/vcd/test_layout.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "vcd.h"
int CdInit(void);

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static unsigned rd32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

static int read_lba(int lba, unsigned char *out2048)
{
    unsigned char raw[2352];
    int ok = vcd_read_sector(lba + 150, raw);
    memcpy(out2048, raw + 24, 2048);
    return ok;
}

/* read `size` bytes starting at byte `off` of the extent at `lba` through sectors */
static int read_bytes(int lba, long off, long size, unsigned char *dst)
{
    unsigned char s[2048];
    while (size > 0) {
        long so = off / 2048, in = off % 2048, n = 2048 - in;
        if (n > size) n = size;
        if (!read_lba(lba + (int)so, s)) return 0;
        memcpy(dst, s + in, n); dst += n; off += n; size -= n;
    }
    return 1;
}

int main(int argc, char **argv)
{
    /* argv[1] = stage dir (also VCD_ROOT); argv[2] = JP LUMP.BIN; argv[3] = JP LUMP.DIR (expected sources) */
    unsigned char sec[2048], *buf;
    int root, rlen, s, n = 0, lump_lba = -1;
    long lump_size = 0;
    struct { char name[16]; int lba; long size; } ent[64];
    if (argc < 2) return 2;
    CdInit();
    read_lba(16, sec);
    CHECK(!memcmp(sec + 1, "CD001", 5), "PVD");
    root = (int)rd32(sec + 158); rlen = (int)rd32(sec + 166);
    printf("PVD volume space %u sectors, root dir at %d\n", rd32(sec + 80), root);
    for (s = root; s < root + (rlen + 2047) / 2048; s++) {
        int off = 0;
        read_lba(s, sec);
        while (off < 2048 && sec[off]) {
            int L = sec[off], nl = sec[off + 32], i;
            if (!(sec[off + 25] & 2) && nl > 2) {
                for (i = 0; i < nl && sec[off + 33 + i] != ';'; i++) ent[n].name[i] = (char)toupper(sec[off + 33 + i]);
                ent[n].name[i] = 0; ent[n].lba = (int)rd32(sec + off + 2); ent[n].size = (long)rd32(sec + off + 10);
                n++;
            }
            off += L;
        }
    }
    printf("%d files in ISO root\n", n);
    /* overlaps */
    for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) {
        long a0 = ent[i].lba, a1 = a0 + (ent[i].size + 2047) / 2048, b0 = ent[j].lba, b1 = b0 + (ent[j].size + 2047) / 2048;
        CHECK(a1 <= b0 || b1 <= a0, "overlap %s [%ld,%ld) %s [%ld,%ld)", ent[i].name, a0, a1, ent[j].name, b0, b1);
    }
    /* staged files byte-identical through the sector path */
    for (int i = 0; i < n; i++) {
        char path[256]; FILE *f; long sz, got = 0; unsigned char *a, *b;
        snprintf(path, sizeof path, "%s/%s", argv[1], ent[i].name);
        f = fopen(path, "rb");
        if (!f) continue;   /* not staged */
        fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
        CHECK(sz == ent[i].size, "%s: staged size %ld != ISO size %ld", ent[i].name, sz, ent[i].size);
        a = malloc(sz ? sz : 1); b = malloc(sz ? sz : 1);
        got = (long)fread(a, 1, sz, f); fclose(f);
        CHECK(got == sz, "%s short read", ent[i].name);
        CHECK(read_bytes(ent[i].lba, 0, sz, b), "%s read past end of disc", ent[i].name);
        CHECK(!memcmp(a, b, sz), "%s differs through the vcd path", ent[i].name);
        printf("  %-14s lba %-7d %10ld bytes %s\n", ent[i].name, ent[i].lba, ent[i].size, memcmp(a, b, sz) ? "MISMATCH" : "ok");
        if (!strcmp(ent[i].name, "LUMP.BIN")) { lump_lba = ent[i].lba; lump_size = ent[i].size; }
        free(a); free(b);
    }
    /* LUMP.DIR members of the JP LUMP.BIN */
    if (argc >= 4 && lump_lba >= 0) {
        FILE *fd = fopen(argv[3], "rb"), *fl = fopen(argv[2], "rb");
        long dsz; unsigned cnt; int members = 0; long maxend = 0;
        if (!fd || !fl) { printf("FAIL: cannot open JP LUMP files\n"); return 1; }
        fseek(fd, 0, SEEK_END); dsz = ftell(fd); fseek(fd, 0, SEEK_SET);
        buf = malloc(dsz); fread(buf, 1, dsz, fd);
        CHECK(!memcmp(buf, "LDIR", 4), "LUMP.DIR magic");
        cnt = rd32(buf + 4);
        for (unsigned i = 0; i < cnt; i++) {
            const unsigned char *e = buf + 8 + i * 20;
            long off = (long)rd32(e), size = (long)rd32(e + 4);
            unsigned char *a, *b;
            if (off + size > maxend) maxend = off + size;
            CHECK(off + size <= lump_size, "member %u (%.12s) [%ld,+%ld) beyond ISO LUMP.BIN size %ld", i, e + 8, off, size, lump_size);
            if (!size) continue;
            a = malloc(size); b = malloc(size);
            fseek(fl, off, SEEK_SET);
            CHECK((long)fread(a, 1, size, fl) == size, "JP LUMP short read member %u", i);
            CHECK(read_bytes(lump_lba, off, size, b), "member %u (%.12s) unreadable", i, e + 8);
            CHECK(!memcmp(a, b, size), "member %u (%.12s) differs", i, e + 8);
            free(a); free(b); members++;
        }
        printf("LUMP.DIR: %u entries, %d with data checked, last byte used %ld of %ld\n", cnt, members, maxend, lump_size);
    }
    printf(fails ? "%d FAILURES\n" : "ALL OK\n", fails);
    return fails != 0;
}
