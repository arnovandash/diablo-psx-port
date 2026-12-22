/* platform/hostfs.h -- the host's persistent file store, the only thing the memory card emulation and the
 * settings code talk to. Whole-file operations inside one directory under a root, so a backend can be swapped:
 * browser = IDBFS (IndexedDB) mounted at /saves, native = a plain directory, DS = SD card through libfat.
 * Names are plain file names (no slashes). All calls are synchronous; durability (browser: IndexedDB flush) is
 * requested with hostfs_sync() after a write and may complete later. */
#ifndef HOSTFS_H
#define HOSTFS_H

#include <stdio.h>

#define HOSTFS_NAME_MAX 24

/* Mount/load the store. Must run before the game starts (browser: pulls IndexedDB into the in-memory FS). */
void hostfs_init(void);
/* Read a whole file into a malloc'd buffer (caller frees). Returns 0 on success, -1 if missing or unreadable. */
int hostfs_get(const char *dir, const char *name, unsigned char **data, long *size);
/* Create or replace a file atomically enough for a save (written whole, then synced). 0 on success. */
int hostfs_put(const char *dir, const char *name, const void *data, long size);
/* Streamed access, for files too large to hold in RAM a second time (a game save is 80 KB; the DS heap has no such
 * block to spare). Read: an open FILE, or NULL if missing. Write: goes to NAME.tmp; hostfs_close_write(ok = 1)
 * replaces NAME with it, ok = 0 throws it away and leaves the old NAME untouched. */
FILE *hostfs_open_read(const char *dir, const char *name);
FILE *hostfs_open_write(const char *dir, const char *name);
int hostfs_close_write(FILE *f, const char *dir, const char *name, int ok);
/* Size in bytes, or -1 if missing. */
long hostfs_size(const char *dir, const char *name);
/* Delete a file. 0 on success, -1 if it does not exist. */
int hostfs_del(const char *dir, const char *name);
/* List regular files of a directory, sorted by name; at most max names of HOSTFS_NAME_MAX chars. Returns the count. */
int hostfs_list(const char *dir, char names[][HOSTFS_NAME_MAX], int max);
/* Request that everything written so far becomes durable (browser: IDBFS syncfs). */
void hostfs_sync(void);

#endif
