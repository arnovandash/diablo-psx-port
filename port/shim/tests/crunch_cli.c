/* Test helper: crunch_cli c WINDOW in out | crunch_cli d in out OUTLEN */
#include <stdio.h>
#include <stdlib.h>
int crunch(const unsigned char *, unsigned char *, int, int);
int decrunch(unsigned char *, const unsigned char *, int);
static unsigned char *slurp(const char *f, long *n)
{
    FILE *fp = fopen(f, "rb");
    unsigned char *b;
    if (!fp) { perror(f); exit(2); }
    fseek(fp, 0, SEEK_END); *n = ftell(fp); fseek(fp, 0, SEEK_SET);
    b = malloc(*n + 16);
    if (fread(b, 1, *n, fp) != (size_t)*n) exit(2);
    fclose(fp);
    return b;
}
int main(int argc, char **argv)
{
    long n;
    unsigned char *in, *out;
    FILE *fp;
    if (argc >= 5 && argv[1][0] == 'c') {
        in = slurp(argv[3], &n);
        out = malloc(n * 2 + 1024);
        int r = crunch(in, out, (int)n, atoi(argv[2]));
        fp = fopen(argv[4], "wb"); fwrite(out, 1, r, fp); fclose(fp);
        return 0;
    }
    if (argc >= 5 && argv[1][0] == 'd') {
        long outlen = atol(argv[4]);
        in = slurp(argv[2], &n);
        out = calloc(outlen + 16, 1);
        int r = decrunch(out, in, (int)n);
        fp = fopen(argv[3], "wb"); fwrite(out, 1, outlen, fp); fclose(fp);
        printf("%d\n", r);
        return 0;
    }
    return 1;
}
