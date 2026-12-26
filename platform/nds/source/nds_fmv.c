/* platform/nds/source/nds_fmv.c -- movie player.
 *
 * Replaces the game's own player (recon/psxsrc/fmv.cpp). Decoding the PS1 format on the ARM9 took 42 to 68 ms of the
 * 66 ms a frame has, so the movies are converted on the host (tools/convert_movies.py): 256x115 pixels of one byte, a
 * palette and 1470 stereo samples per frame, 15 frames/s. Here they are only copied: pixels to one of four bitmaps in
 * VRAM A and B, sound to the mixer.
 *
 * The sound is the clock: a frame is shown when its sound is heard. Up to three frames wait in VRAM, which covers slow
 * card reads; when the card cannot keep up, pictures are dropped and the sound goes on. */
#include <nds.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>

#define W 256
#define H 115
#define TOP_LINE     38
#define SAMPLES      1470
#define VIDEO_BYTES  30208       /* palette 512, pixels, padding */
#define SOUND_BYTES  6144
#define OUT_LATENCY  2048        /* samples between the mixer and the speaker (OUT_BUF in nds_spu.c) */
#define SLOTS        4           /* 64 KB bitmaps */

extern void *nds_gpu_movie_begin(void);          /* 32 KB of scratch memory; takes VRAM A, B and the display */
extern void  nds_gpu_movie_end(void);
extern void  nds_spu_movie_start(void);
extern void  nds_spu_movie_stop(void);
extern int   nds_spu_movie_space(void);          /* stereo samples that fit */
extern void  nds_spu_movie_push(const int16_t *pcm, int samples);
extern int   nds_spu_movie_pos(void);            /* samples mixed so far */
extern volatile uint32_t nds_spu_movie_dry;      /* mixes that ran out of movie sound */
extern void  nds_call_io(void (*fn)(void *), void *arg);
extern void  nds_alive(void);
extern void  nds_lid_poll(void);
extern void  nds_debug_puts(const char *s);
extern unsigned int nds_platform_ms(void);
extern volatile int nds_where;

typedef struct { const char *name; int result; } Play;

static uint16_t pals[SLOTS][256] __attribute__((aligned(32)));
static int16_t  pcm[SOUND_BYTES / 2] __attribute__((aligned(32)));
static int      slot_at[SLOTS];
static int      shown, filled;   /* frames put on screen and frames written; slot = number % SLOTS */

static int skip_key(void)
{
    uint32_t k;
    scanKeys();
    k = keysDown();
    if (k & KEY_START) return 2;
    return (k & (KEY_A | KEY_B | KEY_TOUCH)) ? 1 : 0;
}

static int heard(void) { return nds_spu_movie_pos() - OUT_LATENCY; }

/* Waits for one VBlank and puts the next frame on screen when its time has come. */
static void tick(void)
{
    int go = -1;
    while (shown < filled && heard() >= slot_at[shown % SLOTS]) go = shown++ % SLOTS;
    if (go >= 0) DC_FlushRange(pals[go], 512);
    swiWaitForVBlank();
    if (go >= 0) {
        dmaCopyWords(3, pals[go], BG_PALETTE, 512);
        REG_BG2CNT = BG_BMP8_256x256 | BG_BMP_BASE(go * 4) | BG_PRIORITY(0);
    }
    nds_alive();
    nds_lid_poll();
}

static int rd(int fd, void *to, int bytes, uint32_t *total, uint32_t *worst)
{
    uint32_t t = nds_platform_ms();
    int n;
    nds_where = 1;
    n = (int)read(fd, to, (size_t)bytes);
    nds_where = 0;
    t = nds_platform_ms() - t;
    *total += t;
    if (t > *worst) *worst = t;
    return n == bytes;
}

static void play_io(void *arg)
{
    Play *p = arg;
    char b[160];
    uint8_t *buf;
    int fd, n, frames, start = 0, dropped = 0, key = 0, i;
    uint32_t ms = 0, worst = 0, dry;

    p->result = 0;
    snprintf(b, sizeof b, "fat:/diablo/%.8s", p->name);
    if (strchr(b + 12, '.')) *strchr(b + 12, '.') = 0;
    strcat(b, ".DSV");
    fd = open(b, O_RDONLY);
    if (fd < 0 || read(fd, pcm, 512) != 512 || memcmp(pcm, "DSV1", 4) || ((uint32_t *)(void *)pcm)[1] != W ||
        ((uint32_t *)(void *)pcm)[2] != H) {
        if (fd >= 0) close(fd);
        snprintf(b, sizeof b, "[fmv] %s: no converted file (tools/convert_movies.py)", p->name);
        nds_debug_puts(b);
        return;
    }
    frames = (int)((uint32_t *)(void *)pcm)[3];
    buf = nds_gpu_movie_begin();
    shown = filled = 0;

    REG_BG2PA = 256; REG_BG2PB = 0; REG_BG2PC = 0; REG_BG2PD = 256;
    REG_BG2X = 0;    REG_BG2Y = -TOP_LINE * 256;
    REG_BG2CNT = BG_BMP8_256x256 | BG_BMP_BASE(0) | BG_PRIORITY(0);
    BG_PALETTE[0] = 0;
    swiWaitForVBlank();
    videoSetMode(MODE_5_2D | DISPLAY_BG2_ACTIVE);
    skip_key();
    nds_spu_movie_start();

    for (n = 0; n < frames && !key; n++) {
        while (!key && (filled - shown >= SLOTS - 1 || nds_spu_movie_space() < SAMPLES)) { tick(); key = skip_key(); }
        if (key) break;
        if (n > 3 && heard() > start) {
            /* late already: skip the picture */
            if (lseek(fd, VIDEO_BYTES, SEEK_CUR) < 0) break;
            dropped++;
        } else {
            int s = filled % SLOTS;
            if (!rd(fd, buf, VIDEO_BYTES, &ms, &worst)) break;
            memcpy(pals[s], buf, 512);
            DC_FlushRange(buf + 512, W * H);
            dmaCopyWords(3, buf + 512, (void *)(0x06000000 + s * 0x10000), W * H);
            slot_at[s] = start;
            filled++;
        }
        if (!rd(fd, pcm, SOUND_BYTES, &ms, &worst)) break;
        nds_spu_movie_push(pcm, SAMPLES);
        start += SAMPLES;
        if (shown < filled && heard() >= slot_at[shown % SLOTS]) tick();
        nds_alive();
        { extern volatile uint32_t nds_progress; nds_progress++; }
        key = skip_key();
    }
    /* let the last sound out: first the mixer, then what it has buffered */
    for (i = 0; i < 30 && !key && nds_spu_movie_pos() < start; i++) { tick(); key = skip_key(); }
    dry = nds_spu_movie_dry;
    for (i = 0; i < 6 && !key; i++) tick();
    nds_spu_movie_stop();
    nds_gpu_movie_end();
    close(fd);
    snprintf(b, sizeof b, "[fmv] %s frames=%d of %d dropped=%d dry=%lu read=%lums avg %lums worst%s", p->name, n, frames, dropped,
             (unsigned long)dry, (unsigned long)(ms / (uint32_t)(n + 1)), (unsigned long)worst, key ? ", skipped" : "");
    nds_debug_puts(b);
    /* the same press must not reach the menu */
    for (i = 0; key && i < 60; i++) {
        swiWaitForVBlank();
        nds_alive();
        { extern volatile uint32_t nds_progress; nds_progress++; }
        scanKeys();
        if (!(keysHeld() & (KEY_START | KEY_A | KEY_B | KEY_TOUCH))) break;
    }
    p->result = key;
}

/* Plays a movie from the card. 0: to the end (or not there), 1: skipped, 2: skipped with Start (skip what follows too). */
int nds_fmv_play(const char *name)
{
    Play p;
    p.name = strcmp(name, "DIABEND.MOV") ? name : "DIABEND1.MOV";   /* the English ending */
    p.result = 0;
    nds_call_io(play_io, &p);
    return p.result;
}
