/* port/shim/ddx_posix.c -- host replacement for recon/eaclib/ddx.c (the Sony dev-kit "DDX" file link,
 * a parallel-port protocol at 0x1F060000 that served PC files to the console).  On the port the same
 * API is mapped onto stdio (Emscripten MEMFS/NODEFS/preloaded files work), which lets psxsrc/datio.cpp
 * (DatIO) read loose files by name.  ddx.c itself is compiled out under DIABLO_PORT.
 * stdio (not open/lseek/read) is used on purpose: the PSX BIOS file API (open/close/lseek/read/write,
 * used for memory cards) has the same names as the POSIX calls and is PsyCross's business.
 * Return conventions match the original: -1 on error.  Open modes: 0 = read, 1 = write, 2 = read/write.
 * lseek modes: 0 = set, 1 = current, 2 = end.  Handles are small integers (index + 1). */
#include <stdio.h>

#define DDX_MAX_FILES 32
static FILE *ddx_files[DDX_MAX_FILES];

static long ddx_register(FILE *f)
{
    int i;
    if (!f)
        return -1;
    for (i = 0; i < DDX_MAX_FILES; i++) {
        if (!ddx_files[i]) {
            ddx_files[i] = f;
            return i + 1;
        }
    }
    fclose(f);
    return -1;
}

static FILE *ddx_get(long handle)
{
    return (handle >= 1 && handle <= DDX_MAX_FILES) ? ddx_files[handle - 1] : NULL;
}

void DDXinit(void) {}

long DDXopen(unsigned char *name, long mode)
{
    return ddx_register(fopen((const char *)name, mode == 0 ? "rb" : (mode == 1 ? "wb" : "r+b")));
}

long DDXcreate(unsigned char *name, long mode)
{
    (void)mode;
    return ddx_register(fopen((const char *)name, "w+b"));
}

long DDXclose(long handle)
{
    FILE *f = ddx_get(handle);
    if (!f)
        return -1;
    ddx_files[handle - 1] = NULL;
    return fclose(f) == 0 ? 0 : -1;
}

long DDXread(long handle, char *buf, long len)
{
    FILE *f = ddx_get(handle);
    if (!f)
        return -1;
    if (len == 0)
        return 0;
    return (long)fread(buf, 1, (size_t)len, f);
}

long DDXwrite(long handle, char *buf, long len)
{
    FILE *f = ddx_get(handle);
    if (!f)
        return -1;
    if (len == 0)
        return 0;
    return (long)fwrite(buf, 1, (size_t)len, f);
}

long DDXlseek(long handle, long offset, long mode)
{
    FILE *f = ddx_get(handle);
    if (!f || fseek(f, offset, mode == 1 ? SEEK_CUR : (mode == 2 ? SEEK_END : SEEK_SET)) != 0)
        return -1;
    return ftell(f);
}

void DDXpollhost(void) {}
void DDXputchar(char c) { (void)c; }
