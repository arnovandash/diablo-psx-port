/* platform/memcard_host.c -- the PS1 memory card as plain files. Replaces PsyQ LIBCARD and the BIOS file API
 * ("bu00:" / "bu10:") for the game: two virtual cards that are always present and formatted, each a hostfs
 * directory (card0, card1). Every card file the game writes ("BISLPS-01416-DIAB-01" = the game save,
 * "-69" = options, "-88" = characters, each with its 512 byte header) is one file with the same name in that
 * directory, so one save slot is one file; the game's own two card slots give two save slots. Whole-file
 * semantics are enough because the game only ever reads/writes a whole file between open and close, so no card
 * image is needed. The store (browser IndexedDB, native dir, later DS SD card) is platform/hostfs.h. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "hostfs.h"

extern void DeliverEvent(unsigned long desc, long spec);

#define HwCARD  0xf0000011UL
#define SwCARD  0xf4000001UL
#define EvSpIOE 0x0004
#define MAX_FILES 15          /* a real card holds 15 blocks; the game's directory arrays hold 16 entries */
#define MAX_FD 4

static const char *card_dir_name(int card) { return card ? "card1" : "card0"; }

/* Every LIBCARD call completes at once, successfully, on both event classes (the game polls either). */
static void card_ok(void)
{
    DeliverEvent(HwCARD, EvSpIOE);
    DeliverEvent(SwCARD, EvSpIOE);
}

void InitCARD(long val) { (void)val; }
long StartCARD(void) { return 1; }
void StopCARD(void) { }
void _bu_init(void) { }
long _card_info(long chan) { (void)chan; card_ok(); return 1; }
long _card_clear(long chan) { (void)chan; card_ok(); return 1; }
long _card_load(long chan) { (void)chan; card_ok(); return 1; }
long _card_read(long chan, long block, unsigned char *buf)
{
    (void)chan;
    memset(buf, 0, 128);
    if (block == 0) { buf[0] = 'M'; buf[1] = 'C'; }   /* formatted card signature */
    card_ok();
    return 1;
}
long _card_write(long chan, long block, unsigned char *buf) { (void)chan; (void)block; (void)buf; card_ok(); return 1; }
long _card_wait(long chan) { (void)chan; return 1; }
long _card_status(long chan) { (void)chan; return 0; }
long _card_auto(long v) { (void)v; return 0; }
long _card_chan(void) { return 0; }
long _card_format(long chan) { (void)chan; card_ok(); return 1; }
long _new_card(void) { return 0; }

static long last_errno;
long _get_errno(void) { return last_errno; }

/* ---- BIOS file API on top of hostfs ---- */
struct DIRENTRY { char name[20]; long attr; long size; struct DIRENTRY *next; long head; char system[4]; };

typedef struct {
    int used, write, card;
    char name[HOSTFS_NAME_MAX];
    unsigned char *buf;
    long size, cap, pos;
} Fd;
static Fd fds[MAX_FD];

/* "bu00:NAME" -> card 0/1 and NAME; -1 if not a card path */
static int parse_path(const char *path, char *name)
{
    int card;
    if (strncmp(path, "bu", 2) != 0 || (path[2] != '0' && path[2] != '1') || path[4] != ':') return -1;
    card = path[2] - '0';
    strncpy(name, path + 5, HOSTFS_NAME_MAX - 1);
    name[HOSTFS_NAME_MAX - 1] = 0;
    return card;
}

long psx_open(const char *path, long flags)
{
    char name[HOSTFS_NAME_MAX];
    int card = parse_path(path, name), i;
    Fd *f;
    if (card < 0 || !name[0]) return -1;
    for (i = 0; i < MAX_FD && fds[i].used; i++) ;
    if (i == MAX_FD) return -1;
    f = &fds[i];
    memset(f, 0, sizeof *f);
    f->card = card;
    strcpy(f->name, name);
    if (flags & 0x200) {   /* FCREAT: create or replace; the game passes the block count in the high word */
        char names[MAX_FILES + 2][HOSTFS_NAME_MAX];
        int n = hostfs_list(card_dir_name(card), names, MAX_FILES + 1), j, exists = 0;
        for (j = 0; j < n; j++) if (!strcmp(names[j], name)) exists = 1;
        if (!exists && n >= MAX_FILES) { last_errno = 28; return -1; }   /* ENOSPC */
        f->write = 1;
    } else {
        if (hostfs_get(card_dir_name(card), name, &f->buf, &f->size) != 0) { last_errno = 2; return -1; }
        f->write = (flags & 2) != 0;
    }
    f->used = 1;
    printf("[card] open card%d %s %s size=%ld\n", card, name, f->write ? "write" : "read", f->size);
    return i;
}

long psx_close(long fd)
{
    Fd *f;
    long r = 0;
    if (fd < 0 || fd >= MAX_FD || !fds[fd].used) return -1;
    f = &fds[fd];
    if (f->write && hostfs_put(card_dir_name(f->card), f->name, f->buf, f->size) != 0) { last_errno = 5; r = -1; }
    printf("[card] close card%d %s%s size=%ld\n", f->card, f->name, f->write ? " (saved)" : "", f->size);
    free(f->buf);
    f->used = 0;
    return r;
}

long psx_read(long fd, void *buf, long n)
{
    Fd *f;
    if (fd < 0 || fd >= MAX_FD || !fds[fd].used || fds[fd].write) return -1;
    f = &fds[fd];
    if (n > f->size - f->pos) n = f->size - f->pos;
    if (n < 0) n = 0;
    memcpy(buf, f->buf + f->pos, n);
    f->pos += n;
    return n;
}

long psx_write(long fd, void *buf, long n)
{
    Fd *f;
    if (fd < 0 || fd >= MAX_FD || !fds[fd].used || !fds[fd].write) return -1;
    f = &fds[fd];
    if (f->pos + n > f->cap) {
        long nc = (f->pos + n) * 2 + 4096;
        unsigned char *nb = (unsigned char *)realloc(f->buf, nc);
        if (!nb) { last_errno = 12; return -1; }
        f->buf = nb;
        f->cap = nc;
    }
    memcpy(f->buf + f->pos, buf, n);
    f->pos += n;
    if (f->pos > f->size) f->size = f->pos;
    return n;
}

long erase(const char *path)
{
    char name[HOSTFS_NAME_MAX];
    int card = parse_path(path, name);
    return card >= 0 && hostfs_del(card_dir_name(card), name) == 0;
}

long format(const char *dev)
{
    char names[MAX_FILES + 2][HOSTFS_NAME_MAX];
    int card = (dev[2] == '1'), n, i;
    n = hostfs_list(card_dir_name(card), names, MAX_FILES + 1);
    for (i = 0; i < n; i++) hostfs_del(card_dir_name(card), names[i]);
    return 1;
}

static char dir_names[MAX_FILES + 1][HOSTFS_NAME_MAX];
static int dir_count, dir_next;

static void fill_entry(struct DIRENTRY *d, int card, int i)
{
    unsigned char *data;
    long size = 0;
    memset(d, 0, sizeof *d);
    strncpy(d->name, dir_names[i], 20);   /* a 20 char name has no NUL inside name[20]; the zero attr field ends it, as on the real BIOS */
    if (hostfs_get(card_dir_name(card), dir_names[i], &data, &size) == 0) free(data);
    d->size = (size + 8191) & ~8191L;   /* card files are whole 8 KiB blocks */
}
static int dir_card;

void *firstfile(const char *pat, void *dir)
{
    if (parse_path(pat, dir_names[0]) < 0) return 0;   /* pattern "bu00:*" */
    dir_card = pat[2] - '0';
    dir_count = hostfs_list(card_dir_name(dir_card), dir_names, MAX_FILES);
    dir_next = 0;
    if (dir_count == 0) return 0;
    fill_entry((struct DIRENTRY *)dir, dir_card, dir_next++);
    return dir;
}

void *nextfile(void *dir)
{
    if (dir_next >= dir_count) return 0;
    fill_entry((struct DIRENTRY *)dir, dir_card, dir_next++);
    return dir;
}
