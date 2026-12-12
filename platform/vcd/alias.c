/* platform/vcd/alias.c -- the code is the Japanese build (SLPS-01416) but runs against the USA disc, which lacks
 * a few JP-only files. Names the game looks up are mapped to their USA equivalents before the file lookup. */
#include <string.h>

static const struct { const char *from, *to; } alias[] = {
    { "JLOGO.",     "BOOTLOGO." },   /* JP boot logo screen -> USA boot logo (DAT/HDR/TP) */
    { "LICENSEJ.",  "LICENSEA." },   /* region licence file */
    { "STREAM5.",   "STREAM1." },    /* JP speech archive -> English */
};

/* name is upper case; only the stem before the extension is replaced. */
void vcd_alias_name(char *name)
{
    unsigned i;
    for (i = 0; i < sizeof alias / sizeof alias[0]; i++) {
        size_t n = strlen(alias[i].from);
        if (!strncmp(name, alias[i].from, n)) {
            char tail[32];
            strncpy(tail, name + n, sizeof tail - 1); tail[sizeof tail - 1] = 0;
            strcpy(name, alias[i].to);
            strcat(name, tail);
            return;
        }
    }
}
