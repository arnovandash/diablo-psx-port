/* platform/vcd/vcd.c -- virtual CD-ROM for the Diablo host port.
 *
 * Implements the PsyQ libcd functions the game and EA library call, on top of the files extracted from the
 * user's own disc (tools/extract_disc.py). The disc is addressed by LBA exactly like the real one: the index
 * (vcd.idx, written by platform/vcd/stage_data.sh from data/usa/manifest.json) maps each file to
 * [lba, lba+sectors); sectors 0..23 (system area, ISO9660 volume descriptor, path table and root directory) come
 * from SYSTEM_SECTORS. A sector read yields a 2340/2048 byte payload through CdGetSector like the DMA FIFO.
 *
 * Asynchronous behaviour is simulated: commands complete at the next vcd_poll() (sync callback), reads deliver
 * sector-ready callbacks from vcd_poll() at vcd_sectors_per_second. vcd_poll() is called from every host
 * "interrupt point" (see sdk_shim.c: VSync wrapper, gettick, CD spin loops).
 *
 * Absolute sector numbers here are MSF based (LBA + 150), as in CdlLOC; CdPosToInt/CdIntToPos convert.
 * Data backend: Emscripten MEMFS files under /cd (preloaded). To serve the data lazily over HTTP instead,
 * replace file_read() with an EM_ASYNC_JS range fetch plus chunk cache (see docs in the integration report).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include "vcd.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#define SECTOR_RAW   2352
#define PREGAP       150
#define SYS_SECTORS  24
#ifndef VCD_ROOT
#ifdef __NDS__
#define VCD_ROOT     "fat:/diablo/"
#else
#define VCD_ROOT     "/cd/"
#endif
#endif

typedef struct { unsigned char minute, second, sector, track; } CdlLOC;
typedef struct { CdlLOC pos; unsigned long size; char name[16]; } CdlFILE;
typedef void (*CdlCB)(unsigned char, unsigned char *);

typedef struct {
    char name[20];
    int lba, sectors;
    unsigned int size;
    FILE *fp;
} VFile;

#define MAXFILES 64
static VFile files[MAXFILES];
static int nfiles;
static int total_sectors;
static unsigned char *sysdata;   /* sectors 0..23, 2048 each (user data of system area) */
static int inited;

#ifdef __NDS__
int vcd_sectors_per_second = 300;
#else
int vcd_sectors_per_second = 2400;
#endif
int vcd_trace = 0;   /* set 1 to log every seek */
#ifdef __NDS__
extern unsigned int nds_platform_ms(void);
unsigned long nds_prof_vcd_sectors;
unsigned long nds_prof_vcd_ms;
unsigned long nds_prof_vcd_worst;
#include <unistd.h>
#include <stdint.h>
extern int fatInitLookupCache(int fd, uint32_t max_buffer_size);   /* libnds fat.h */
#ifndef VCD_SEEK_TABLE
#define VCD_SEEK_TABLE     1024
#define VCD_SEEK_TABLE_MAX 16384
#endif
#endif

/* ---- drive state ---- */
static unsigned char dr_mode = 0x20;     /* last Setmode param */
static int  dr_loc;                       /* absolute sector of last Setloc */
static int  dr_pos;                       /* next sector to deliver while reading */
static int  dr_reading;
static int  dr_stat = 0x02;
static CdlCB ready_cb, sync_cb;
static int  sync_pending;                 /* a command completed, sync callback not yet delivered */
static unsigned char sync_result[8];
static unsigned char sectbuf[SECTOR_RAW]; /* current sector payload (header at 12-byte offset like mode 2340) */
static int  sect_cursor, sect_len, sect_valid;
#ifdef __NDS__
typedef unsigned int vcd_time;   /* milliseconds as integers: the DS has no FPU */
static unsigned int frac_budget;   /* sectors x 1000 */
#define FRAC_ONE 1000u
#else
typedef double vcd_time;
static double frac_budget;
#define FRAC_ONE 1
#endif
static vcd_time last_poll_ms;
static int in_poll;

/* CdRead state (blocking-style API built on the same reader) */
static int rd_active, rd_sectors_left, rd_mode;
static unsigned char *rd_dst;

static void vlog(const char *s)
{
    printf("[vcd] %s\n", s);
#ifdef __NDS__
    {
        char buf[128];
        extern void nds_debug_puts(const char *msg);
        snprintf(buf, sizeof buf, "[vcd] %s", s);
        nds_debug_puts(buf);
    }
#endif
}

static vcd_time now_ms(void)
{
#ifdef __EMSCRIPTEN__
    return emscripten_get_now();
#elif defined(__NDS__)
    extern unsigned int nds_platform_ms(void);
    return nds_platform_ms();
#else
    return 0;
#endif
}

static int bcd(int v) { return ((v / 10) << 4) | (v % 10); }
static int unbcd(int v) { return (v >> 4) * 10 + (v & 15); }

/* ------------------------------------------------------------------------------------------------ index */
static void load_index(void)
{
    FILE *f = fopen(VCD_ROOT "vcd.idx", "r");
    char line[256];
    if (!f) { vlog("ERROR: /cd/vcd.idx missing, no disc data staged"); return; }
    while (fgets(line, sizeof line, f)) {
        char name[64]; int lba, sectors; unsigned int size;
        if (line[0] == '#') continue;
        if (sscanf(line, "%63s %d %d %u", name, &lba, &sectors, &size) == 4) {
            if (!strcmp(name, "@total")) { total_sectors = lba; continue; }
            if (nfiles < MAXFILES) {
                VFile *v = &files[nfiles++];
                strncpy(v->name, name, sizeof v->name - 1);
                v->lba = lba; v->sectors = sectors; v->size = size; v->fp = NULL;
            }
        }
    }
    fclose(f);
    sysdata = (unsigned char *)calloc(SYS_SECTORS, 2048);
    f = fopen(VCD_ROOT "SYSTEM_SECTORS", "rb");
    if (f) {
        /* system_sectors.bin holds 24 raw 2352 byte sectors or 24x2048; detect by size */
        long n; fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
        if (n == SYS_SECTORS * SECTOR_RAW) {
            int i; unsigned char raw[SECTOR_RAW];
            for (i = 0; i < SYS_SECTORS; i++) { if (fread(raw, 1, SECTOR_RAW, f) == SECTOR_RAW) memcpy(sysdata + i * 2048, raw + 24, 2048); }
        } else {
            fread(sysdata, 1, SYS_SECTORS * 2048, f);
        }
        fclose(f);
    } else vlog("WARNING: /cd/SYSTEM_SECTORS missing");
    printf("[vcd] index: %d files, %d sectors\n", nfiles, total_sectors);
}

static VFile *find_by_lba(int lba)
{
    int i;
    for (i = 0; i < nfiles; i++)
        if (lba >= files[i].lba && lba < files[i].lba + files[i].sectors) return &files[i];
    return NULL;
}

static int ci_equal(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) return 0;
    return *a == *b;
}

static VFile *find_by_name(const char *n)
{
    int i;
    for (i = 0; i < nfiles; i++)
        if (ci_equal(files[i].name, n)) return &files[i];
    return NULL;
}

/* backend: read 2048 bytes of user data at LBA. Returns 1 if the sector exists. */
static int read_user_io(int lba, unsigned char *dst)
{
    VFile *v;
    static int last_lba = -100, log_count;
    last_lba = lba;
    if (lba >= 0 && lba < SYS_SECTORS) { memcpy(dst, sysdata + lba * 2048, 2048); return 1; }
    v = find_by_lba(lba);
    if (!v) { memset(dst, 0, 2048); return lba < total_sectors; }
    if (!v->fp) {
        char path[96];
        snprintf(path, sizeof path, VCD_ROOT "%s", v->name);
        v->fp = fopen(path, "rb");
        if (!v->fp) { static int e; if (e++ < 5) printf("[vcd] ERROR cannot open %s\n", path); memset(dst, 0, 2048); return 1; }
#ifdef __NDS__
        /* Seeking back in a 70 MB file walks its whole FAT chain on the card; with this table it does not. It needs
         * 8 bytes per fragment. When it does not fit, libnds leaves an unusable table on the file and every later
         * read goes wrong, so the file must be reopened: once with the size it asked for, then without a table. */
        {
            char b[80];
            int size = VCD_SEEK_TABLE, need = fatInitLookupCache(fileno(v->fp), (uint32_t)size);
            if (need != 0) {
                fclose(v->fp);
                v->fp = fopen(path, "rb");
                if (need > 0 && need <= VCD_SEEK_TABLE_MAX / 4 && v->fp) {
                    size = need * 4;
                    if (fatInitLookupCache(fileno(v->fp), (uint32_t)size) != 0) {
                        fclose(v->fp);
                        v->fp = fopen(path, "rb");
                        size = 0;
                    }
                } else {
                    size = 0;
                }
            }
            snprintf(b, sizeof b, "opened %s, seek table %d bytes (need %d words)", v->name, size, need);
            vlog(b);
            if (!v->fp) { memset(dst, 0, 2048); return 1; }
        }
#endif
    }
    {
        /* Two read-ahead slots, least recently used first out: music and speech play from two places of the same
         * file at once, and one shared buffer was thrown away and re-read (40 to 60 ms each) at every switch. */
#define RA_SLOTS 2
#define RA_BYTES 16384
        static unsigned char ra_buf[RA_SLOTS][RA_BYTES] __attribute__((aligned(32)));
        static struct { VFile *f; int lba, count; unsigned used; } ra[RA_SLOTS];
        static unsigned ra_clock;
        int i, s = 0;
        long n;

        for (i = 0; i < RA_SLOTS; i++)
            if (ra[i].f == v && lba >= ra[i].lba && lba < ra[i].lba + ra[i].count) {
                ra[i].used = ++ra_clock;
                memcpy(dst, ra_buf[i] + (lba - ra[i].lba) * 2048, 2048);
                return 1;
            }
        for (i = 1; i < RA_SLOTS; i++) if (ra[i].used < ra[s].used) s = i;
        {
            long off = (long)(lba - v->lba) * 2048;
#ifdef __NDS__
            extern volatile int nds_where;
            unsigned int t0 = nds_platform_ms();
            nds_where = 1;
            lseek(fileno(v->fp), off, SEEK_SET);
            n = (long)read(fileno(v->fp), ra_buf[s], RA_BYTES);
            nds_where = 0;
            nds_prof_vcd_sectors++;
            t0 = nds_platform_ms() - t0;
            nds_prof_vcd_ms += t0;
            if (t0 > nds_prof_vcd_worst) nds_prof_vcd_worst = t0;
#else
            fseek(v->fp, off, SEEK_SET);
            n = (long)fread(ra_buf[s], 1, RA_BYTES, v->fp);
#endif
        }
        if (n < 0) n = 0;
        ra[s].f = v;
        ra[s].lba = lba;
        ra[s].count = (int)((n + 2047) / 2048);
        ra[s].used = ++ra_clock;
        if (n < RA_BYTES) memset(ra_buf[s] + n, 0, RA_BYTES - n);
        memcpy(dst, ra_buf[s], 2048);
    }
    return 1;
}
#ifdef __NDS__
/* Card access needs more stack than the game's small tasks have. */
extern void nds_call_io(void (*fn)(void *), void *arg);
typedef struct { int lba, ret; unsigned char *dst; } ReadArgs;
static void read_user_call(void *p) { ReadArgs *a = p; a->ret = read_user_io(a->lba, a->dst); }
static int read_user(int lba, unsigned char *dst)
{
    ReadArgs a;
    a.lba = lba; a.ret = 0; a.dst = dst;
    nds_call_io(read_user_call, &a);
    return a.ret;
}
#else
static int read_user(int lba, unsigned char *dst) { return read_user_io(lba, dst); }
#endif

int vcd_read_sector(int abs_sector, unsigned char *dst)
{
    int lba = abs_sector - PREGAP;
    int s = abs_sector / 75 % 60, m = abs_sector / 75 / 60, f = abs_sector % 75;
    if (lba < 0) lba = 0;
    memset(dst, 0, SECTOR_RAW);
    memset(dst + 1, 0xff, 10);
    dst[12] = (unsigned char)bcd(m); dst[13] = (unsigned char)bcd(s); dst[14] = (unsigned char)bcd(f); dst[15] = 2;
    dst[16] = 0; dst[17] = 0; dst[18] = 0x08; dst[19] = 0; dst[20] = 0; dst[21] = 0; dst[22] = 0x08; dst[23] = 0;
    return read_user(lba, dst + 24);
}

/* load sector `abs` into sectbuf according to the data size mode */
static void load_sector(int abs_sector)
{
    unsigned char raw[SECTOR_RAW];
    vcd_read_sector(abs_sector, raw);
    if (dr_mode & 0x20) { memcpy(sectbuf, raw + 12, 2340); sect_len = 2340; }
    else { memcpy(sectbuf, raw + 24, 2048); sect_len = 2048; }
    sect_cursor = 0;
    sect_valid = 1;
}

/* ------------------------------------------------------------------------------------------------ conversions */
int CdPosToInt(CdlLOC *p)
{
    return (unbcd(p->minute) * 60 + unbcd(p->second)) * 75 + unbcd(p->sector) - PREGAP;
}

CdlLOC *CdIntToPos(int i, CdlLOC *p)
{
    i += PREGAP;
    p->track = 0;
    p->minute = (unsigned char)bcd(i / 75 / 60);
    p->second = (unsigned char)bcd(i / 75 % 60);
    p->sector = (unsigned char)bcd(i % 75);
    return p;
}

/* ------------------------------------------------------------------------------------------------ init */
int CdInit(void)
{
    if (!inited) { inited = 1; load_index(); }
    dr_reading = 0; ready_cb = sync_cb = NULL; sync_pending = 0; dr_stat = 0x02;
    last_poll_ms = now_ms();
    return 1;
}

int CdReset(int mode) { (void)mode; dr_reading = 0; sync_pending = 0; sect_valid = 0; rd_active = 0; return 1; }
int CdSetDebug(int level) { (void)level; return 0; }
int CdStatus(void) { return dr_stat; }
int CdMode(void) { return dr_mode; }
int CdLastCom(void) { return 0; }
int CdDiskReady(int mode) { (void)mode; return 2; }
int CdGetDiskType(void) { return 2; }

int CdGetToc(CdlLOC *toc)
{
    /* track 1 starts at 00:02:00; entries are BCD MSF. toc[0] is touched by the caller as a "done" flag. */
    int i, end = total_sectors + PREGAP;
#ifdef __NDS__
    vlog("CdGetToc");
#endif
    for (i = 0; i < 3; i++) { toc[i].minute = 0; toc[i].second = 0x02; toc[i].sector = 0; toc[i].track = 0; }
    toc[2].minute = (unsigned char)bcd(end / 75 / 60); toc[2].second = (unsigned char)bcd(end / 75 % 60);
    toc[2].sector = (unsigned char)bcd(end % 75);
    return 1;
}

CdlFILE *CdSearchFile(CdlFILE *fp, char *name)
{
    char tmp[64]; char *p, *base;
    VFile *v;
    if (!inited) CdInit();
    strncpy(tmp, name, sizeof tmp - 1); tmp[sizeof tmp - 1] = 0;
    if ((p = strchr(tmp, ';'))) *p = 0;
    base = tmp;
    for (p = tmp; *p; p++) if (*p == '\\' || *p == '/') base = p + 1;
    v = find_by_name(base);
    if (!v) { printf("[vcd] CdSearchFile(%s): not found\n", name); return NULL; }
    CdIntToPos(v->lba, &fp->pos);
    fp->size = v->size;
    memset(fp->name, 0, sizeof fp->name);
    snprintf(fp->name, sizeof fp->name, "%s;1", v->name);
    return fp;
}

/* ------------------------------------------------------------------------------------------------ commands */
static void complete(unsigned char *result)
{
    sync_result[0] = (unsigned char)dr_stat;
    if (result) result[0] = (unsigned char)dr_stat;
    sync_pending = 1;
}

int CdControl(unsigned char com, unsigned char *param, unsigned char *result)
{
    if (vcd_trace && (com == 2 || com == 6 || com == 0x1b || com == 9)) {
        static int last_loc = -999; int l = param ? CdPosToInt((CdlLOC *)param) : -1;
        if (l != last_loc) { printf("[vcd] CdControl(0x%02x) LBA=%d %s\n", com, l, find_by_lba(l) ? find_by_lba(l)->name : ""); last_loc = l; }
    }
    switch (com) {
    case 0x01: /* Nop */ break;
    case 0x02: /* Setloc */
        dr_loc = CdPosToInt((CdlLOC *)param) + PREGAP;
        break;
    case 0x06: /* ReadN */
    case 0x1b: /* ReadS */
        if (param) dr_loc = CdPosToInt((CdlLOC *)param) + PREGAP;
        dr_pos = dr_loc; dr_reading = 1; sect_valid = 0; rd_active = 0;
        dr_stat = 0x22;
#ifdef __NDS__
        {
            static int nreads;
            if (++nreads <= 5) vlog("CdControl ReadN/S");
        }
#endif
        break;
    case 0x15: case 0x16: /* SeekL/SeekP */
        if (param) dr_loc = CdPosToInt((CdlLOC *)param) + PREGAP;
        dr_pos = dr_loc;
        break;
    case 0x09: /* Pause */
    case 0x08: /* Stop */
        dr_reading = 0; dr_stat = 0x02; rd_active = 0;
        break;
    case 0x0e: /* Setmode */
        dr_mode = param ? param[0] : 0;
        break;
    case 0x0d: /* Setfilter */
    case 0x0b: case 0x0c: case 0x07: case 0x0a:
        break;
    case 0x11: /* GetlocP: result[0..7] = track,index,mm,ss,ff abs mm ss ff */
        if (result) {
            CdlLOC l; CdIntToPos(dr_pos - PREGAP, &l);
            memset(result, 0, 8);
            result[0] = 1; result[1] = 1; result[2] = l.minute; result[3] = l.second; result[4] = l.sector;
            result[5] = l.minute; result[6] = l.second; result[7] = l.sector;
            return 1;
        }
        break;
    default:
        printf("[vcd] CdControl: unhandled command 0x%02x\n", com);
        break;
    }
    complete(result);
    return 1;
}

int CdControlB(unsigned char com, unsigned char *param, unsigned char *result)
{
    int r = CdControl(com, param, result);
    vcd_poll();   /* blocking variant: the sync callback has run on return */
    return r;
}

int CdControlF(unsigned char com, unsigned char *param) { return CdControl(com, param, NULL); }

int CdSync(int mode, unsigned char *result)
{
    if (mode == 1 && sync_pending) { if (result) result[0] = sync_result[0]; return 1; /* CdlNoIntr */ }
    vcd_poll();
    if (result) result[0] = (unsigned char)dr_stat;
    return 2;   /* CdlComplete */
}

CdlCB CdSyncCallback(CdlCB f) { CdlCB o = sync_cb; sync_cb = f; return o; }
void *CdReadyCallback(void *f) { CdlCB o = ready_cb; ready_cb = (CdlCB)f; return (void *)o; }

int CdReady(int mode, unsigned char *result)
{
    vcd_poll();
    if (result) result[0] = (unsigned char)dr_stat;
    return (sect_valid || rd_active == 0) ? 1 : 0;   /* CdlDataReady */
}

int CdGetSector(void *madr, int size)
{
    int bytes = size * 4;
    if (!sect_valid) { memset(madr, 0, bytes); return 0; }
    if (sect_cursor + bytes > sect_len) bytes = sect_len - sect_cursor > 0 ? sect_len - sect_cursor : 0;
    memcpy(madr, sectbuf + sect_cursor, bytes);
    sect_cursor += bytes;
    return 1;
}

int CdDataSync(int mode) { (void)mode; return 0; }
void CdFlush(void) { }

/* CdRead2: continuous read from the last Setloc'd position with ready callbacks (stream mode). */
int CdRead2(long mode)
{
    dr_mode = (unsigned char)(mode & 0xff);
    dr_pos = dr_loc; dr_reading = 1; sect_valid = 0; dr_stat = 0x22;
    return 1;
}

/* CdRead(sectors, buf, mode): read `sectors` from the Setloc'd position into buf; CdReadSync waits. */
int CdRead(int sectors, unsigned long *buf, int mode)
{
    dr_mode = (unsigned char)mode;
    dr_pos = dr_loc; rd_active = 1; rd_sectors_left = sectors; rd_mode = mode; rd_dst = (unsigned char *)buf;
    dr_stat = 0x22;
    return 1;
}

int CdReadSync(int mode, unsigned char *result)
{
    if (mode == 1) { vcd_poll(); return rd_active ? rd_sectors_left : 0; }
    while (rd_active) vcd_poll();
    if (result) result[0] = 0x02;
    return 0;
}

int CdReadCallback(void *f) { (void)f; return 0; }

/* ------------------------------------------------------------------------------------------------ the "interrupts" */
void vcd_poll(void)
{
    vcd_time now;
    int budget;
    if (in_poll || !inited) return;
    in_poll = 1;
    now = now_ms();

    if (sync_pending) {
        sync_pending = 0;
        if (sync_cb) sync_cb(2 /* CdlComplete */, sync_result);
    }

    if (dr_reading || rd_active) {
#ifdef __NDS__
        frac_budget += (now - last_poll_ms) * (unsigned int)vcd_sectors_per_second;
#else
        frac_budget += (now - last_poll_ms) * vcd_sectors_per_second / 1000.0;
#endif
        if (frac_budget > 64 * FRAC_ONE) frac_budget = 64 * FRAC_ONE;
        budget = (int)(frac_budget / FRAC_ONE);
        frac_budget -= budget * FRAC_ONE;
        while (budget-- > 0 && (dr_reading || rd_active)) {
#ifdef __NDS__
            /* Do not chase lost time through a slow card: hand back to the game after a few ms of reading. */
            if (now_ms() - now > 12) { frac_budget = 0; break; }
#endif
            if (rd_active) {
                int n = (rd_mode & 0x20) ? 2340 : 2048;
                load_sector(dr_pos);
                if (n == 2340) memcpy(rd_dst, sectbuf, 2340); else memcpy(rd_dst, sectbuf, 2048);
                rd_dst += (rd_mode & 0x20) ? 2340 : 2048;
                dr_pos++; sect_valid = 0;
                if (--rd_sectors_left <= 0) { rd_active = 0; dr_stat = 0x02; }
            } else if (ready_cb) {
                unsigned char r[8]; memset(r, 0, sizeof r); r[0] = (unsigned char)dr_stat;
                load_sector(dr_pos);
                dr_pos++;
                ready_cb(1 /* CdlDataReady */, r);
            } else break;   /* nobody listening: sector stays in the drive */
        }
    } else frac_budget = 0;
    last_poll_ms = now;
    in_poll = 0;
}
