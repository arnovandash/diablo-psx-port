/* platform/hostfs.c -- hostfs backend over stdio/POSIX. In the browser the root (/saves) is an IDBFS mount that is
 * loaded from IndexedDB in hostfs_init and flushed by hostfs_sync after each write. See hostfs.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include "hostfs.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define HOSTFS_ROOT "/saves"
#elif defined(__NDS__)
#define HOSTFS_ROOT "fat:/diablo/saves"
#else
#define HOSTFS_ROOT "./saves"
#endif

#ifdef __EMSCRIPTEN__
EM_ASYNC_JS(void, hostfs_js_mount, (void), {
    try { FS.mkdir('/saves'); } catch (e) {}
    try { FS.mount(IDBFS, {}, '/saves'); } catch (e) { console.warn('[hostfs] mount failed', e); return; }
    await new Promise(function (res) {
        FS.syncfs(true, function (err) { if (err) console.warn('[hostfs] load failed', err); res(); });
    });
    Module.hostfsReady = true;
});
EM_JS(void, hostfs_js_sync, (void), {
    if (Module.hostfsReady) FS.syncfs(false, function (err) { if (err) console.warn('[hostfs] sync failed', err); else Module.hostfsSyncs = (Module.hostfsSyncs | 0) + 1; });
});
#endif

static void path_of(char *out, size_t n, const char *dir, const char *name)
{
    if (name && *name) snprintf(out, n, "%s/%s/%s", HOSTFS_ROOT, dir, name);
    else snprintf(out, n, "%s/%s", HOSTFS_ROOT, dir);
}

static void ensure_dir(const char *dir)
{
    char p[160];
#ifdef __NDS__
    mkdir("fat:/diablo", 0777);
#endif
    mkdir(HOSTFS_ROOT, 0777);
    path_of(p, sizeof p, dir, "");
    mkdir(p, 0777);
}

void hostfs_init(void)
{
#ifdef __EMSCRIPTEN__
    hostfs_js_mount();
#else
#ifdef __NDS__
    mkdir("fat:/diablo", 0777);
#endif
    mkdir(HOSTFS_ROOT, 0777);
#endif
    printf("[hostfs] ready at %s\n", HOSTFS_ROOT);
}

int hostfs_get(const char *dir, const char *name, unsigned char **data, long *size)
{
    char p[160];
    FILE *f;
    long n;
    path_of(p, sizeof p, dir, name);
    f = fopen(p, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    *data = (unsigned char *)malloc(n > 0 ? n : 1);
    if (!*data || (n > 0 && fread(*data, 1, n, f) != (size_t)n)) { free(*data); fclose(f); return -1; }
    fclose(f);
    *size = n;
    return 0;
}

FILE *hostfs_open_read(const char *dir, const char *name)
{
    char p[160];
    path_of(p, sizeof p, dir, name);
    return fopen(p, "rb");
}

long hostfs_size(const char *dir, const char *name)
{
    FILE *f = hostfs_open_read(dir, name);
    long n;
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fclose(f);
    return n;
}

static void tmp_path_of(char *out, size_t n, const char *dir, const char *name)
{
    char p[160];
    path_of(p, sizeof p, dir, name);
    snprintf(out, n, "%s.tmp", p);
}

FILE *hostfs_open_write(const char *dir, const char *name)
{
    char tmp[170];
    ensure_dir(dir);
    tmp_path_of(tmp, sizeof tmp, dir, name);
    return fopen(tmp, "wb");
}

int hostfs_close_write(FILE *f, const char *dir, const char *name, int ok)
{
    char p[160], tmp[170];
    path_of(p, sizeof p, dir, name);
    tmp_path_of(tmp, sizeof tmp, dir, name);
    if (fclose(f) != 0) ok = 0;
    if (!ok) { remove(tmp); return -1; }
    if (rename(tmp, p) != 0) {
        /* FAT rename does not replace an existing file (POSIX does): drop the old one first */
        remove(p);
        if (rename(tmp, p) != 0) { remove(tmp); return -1; }
    }
    hostfs_sync();
    return 0;
}

int hostfs_put(const char *dir, const char *name, const void *data, long size)
{
    FILE *f = hostfs_open_write(dir, name);
    if (!f) return -1;
    return hostfs_close_write(f, dir, name, size <= 0 || fwrite(data, 1, size, f) == (size_t)size);
}

int hostfs_del(const char *dir, const char *name)
{
    char p[160];
    path_of(p, sizeof p, dir, name);
    if (remove(p) != 0) return -1;
    hostfs_sync();
    return 0;
}

static int cmp_names(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

int hostfs_list(const char *dir, char names[][HOSTFS_NAME_MAX], int max)
{
    char p[160];
    DIR *d;
    struct dirent *e;
    int n = 0;
    ensure_dir(dir);
    path_of(p, sizeof p, dir, "");
    d = opendir(p);
    if (!d) return 0;
    while ((e = readdir(d)) != NULL && n < max) {
        size_t l = strlen(e->d_name);
        if (e->d_name[0] == '.' || l >= HOSTFS_NAME_MAX) continue;
        if (l > 4 && !strcmp(e->d_name + l - 4, ".tmp")) continue;
        strcpy(names[n++], e->d_name);
    }
    closedir(d);
    qsort(names, n, HOSTFS_NAME_MAX, cmp_names);
    return n;
}

void hostfs_sync(void)
{
#ifdef __EMSCRIPTEN__
    hostfs_js_sync();
#endif
}
