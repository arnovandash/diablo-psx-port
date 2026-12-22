/* platform/nds/source/nds_spu.c -- PS1 SPU (LIBSPU) on the Nintendo DS.
 *
 * The game drives the SPU directly: it uploads PS1 ADPCM sound banks and stream buffers into SPU RAM and keys
 * voices on with a start address, pitch and volume. Here SPU RAM is a 512 KB copy in main RAM (the game's work
 * arena was shrunk to pay for it), the 24 voices are decoded and mixed in software on the ARM9, and the mix
 * goes out as one Maxmod stream (stereo, 16-bit). The ARM7 runs the stock Maxmod core.
 *
 * Mixing runs from the 1 ms timer interrupt every SPU_TICK_MS (nds_spu_tick), so slow frames and SD card reads
 * cannot starve the output. It re-enables interrupts while it mixes: the VBlank interrupt owns a tight texture
 * upload window and must be able to cut in. The game side takes spu_lock around its register and SPU RAM
 * writes; a tick that finds the lock taken is run when the lock is released.
 *
 * Like PsyCross (the browser build's SPU), there is no ADSR and no reverb: a voice plays at its volume from key
 * on until key off (a short release) or the end of its sample. Loops follow the ADPCM block flags. */
#include <nds.h>
#include <maxmod9.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <libspu.h>

extern void nds_debug_puts(const char *s);

#define SPU_RAM_BYTES 0x80000
#define NVOICES       24
#define OUT_RATE      22050
#define OUT_BUF       2048          /* samples buffered by Maxmod: about 93 ms */
#define RELEASE_STEP  0x0400        /* envelope drop per output sample after key off: about 1.5 ms */
#ifndef NDS_SPU_DEBUG
#define NDS_SPU_DEBUG 0             /* 1: [snd] meter in the log every 5 s, and the bench PCM capture */
#endif

static uint8_t spu_ram[SPU_RAM_BYTES] __attribute__((aligned(4)));

typedef struct {
    uint32_t addr;          /* next ADPCM block to decode (byte address) */
    uint32_t start;         /* start address (SPU_VOICE_WDSA) */
    uint32_t loop;          /* loop address: set by key on and by blocks with the loop-start flag */
    uint32_t step;          /* source samples per output sample, 16.16 */
    uint32_t frac;
    int32_t  s1, s2;        /* ADPCM filter history */
    int16_t  buf[28];
    int      pos;           /* next sample in buf; 28 = decode a block */
    int16_t  prev, cur;     /* for linear interpolation */
    int32_t  vol_l, vol_r;  /* -0x3fff..0x3fff */
    int32_t  env;           /* 0..0x7fff */
    uint16_t pitch;
    uint8_t  active;        /* producing sound */
    uint8_t  keyed;         /* keyed on and not released: key status 1 */
    uint8_t  releasing;
    uint8_t  ended;         /* stopped at the end of its sample, not by key off */
    uint8_t  last_block;    /* the block in buf had the end flag without repeat */
    uint32_t played;        /* ADPCM bytes consumed since key on */
} Voice;

static Voice    voices[NVOICES];
static int32_t  master_l = 0x3fff, master_r = 0x3fff;
static uint32_t xfer_addr;
static int      spu_started;

#define SPU_TICK_MS 8
static volatile int spu_lock, spu_busy, spu_pending;
static void spu_mix_now(void);
#define SPU_ENTER() (spu_lock++)
#define SPU_LEAVE() do { if (--spu_lock == 0 && spu_pending) spu_mix_now(); } while (0)
volatile uint32_t nds_spu_gap_ms;      /* longest time between two mixes, reset by the [hw] log line */
volatile uint32_t nds_spu_underruns;   /* gaps longer than the output buffer */
volatile uint32_t nds_spu_ticks;       /* time spent mixing, in NDS_TICKS units */
extern unsigned int nds_platform_ms(void);
#define NDS_TICKS() ((uint16_t)TIMER_DATA(1))   /* 523656 Hz, started in nds_main.c */

#if NDS_SPU_DEBUG
/* meter, printed to the debug log every 5 s: output peak, voices sounding, mixing cost */
static int32_t  met_peak;
/* bench capture: the last 32768 output samples (mono) in the unused reverb area, read over IPC */
#define CAP_BASE 0x70000
uint32_t nds_spu_cap_pos;
static uint32_t met_fill, met_samples, met_ticks, met_keyons, met_maxact, met_next_ms;
#endif

/* ------------------------------------------------------------------------------------------------- decoding */
static const int8_t adpcm_f0[5] = { 0, 60, 115, 98, 122 };
static const int8_t adpcm_f1[5] = { 0, 0, -52, -55, -60 };

ITCM_CODE static void voice_decode_block(Voice *v)
{
    const uint8_t *b = &spu_ram[v->addr & (SPU_RAM_BYTES - 16)];
    int shift = b[0] & 15, filter = (b[0] >> 4) & 7, flags = b[1], i;
    int32_t s1 = v->s1, s2 = v->s2, f0, f1;
    if (shift > 12) shift = 9;
    if (filter > 4) filter = 4;
    f0 = adpcm_f0[filter];
    f1 = adpcm_f1[filter];
    if (flags & 4) v->loop = v->addr;
    for (i = 0; i < 28; i++) {
        int32_t nib = (b[2 + (i >> 1)] >> ((i & 1) * 4)) & 15, s;
        s = ((int32_t)(int16_t)(nib << 12) >> shift) + ((s1 * f0 + s2 * f1 + 32) >> 6);
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        v->buf[i] = (int16_t)s;
        s2 = s1;
        s1 = s;
    }
    v->s1 = s1;
    v->s2 = s2;
    v->pos = 0;
    v->played += 16;
    v->last_block = 0;
    if (flags & 1) {
        v->addr = v->loop;
        if (!(flags & 2)) v->last_block = 1;   /* end without repeat: the voice stops after this block */
    } else {
        v->addr = (v->addr + 16) & (SPU_RAM_BYTES - 1);
    }
}


extern int sglMasterVolume;   /* options menu, 0..255 */
static inline int movie_vol(void) { return sglMasterVolume < 0 ? 0 : sglMasterVolume > 256 ? 256 : sglMasterVolume; }

/* ------------------------------------------------------------------------------------------------- mixing */
#define MIX_CHUNK 128
static int32_t mix[2 * MIX_CHUNK] DTCM_BSS;

/* Adds n output samples of voice v to mix[]. State lives in locals; the envelope is folded into the volume
 * once per chunk, except while a released voice fades (then per sample). */
ITCM_CODE static void mix_voice(Voice *v, int n)
{
    int32_t *m = mix;
    uint32_t frac = v->frac, step = v->step;
    int32_t prev = v->prev, cur = v->cur;
    int i;
    if (!v->releasing) {
        int32_t gl = (v->vol_l * v->env) >> 15, gr = (v->vol_r * v->env) >> 15;
        for (i = 0; i < n; i++, m += 2) {
            int32_t s;
            frac += step;
            while (frac >= 0x10000) {
                frac -= 0x10000;
                prev = cur;
                if (v->pos >= 28) {
                    if (v->last_block) {
                        v->active = 0; v->keyed = 0; v->ended = 1;
                        goto out;
                    }
                    voice_decode_block(v);
                }
                cur = v->buf[v->pos++];
            }
            s = prev + (((cur - prev) * (int32_t)(frac >> 1)) >> 15);
            m[0] += (s * gl) >> 14;
            m[1] += (s * gr) >> 14;
        }
    } else {
        int32_t env = v->env;
        for (i = 0; i < n; i++, m += 2) {
            int32_t s;
            frac += step;
            while (frac >= 0x10000) {
                frac -= 0x10000;
                prev = cur;
                if (v->pos >= 28) {
                    if (v->last_block) {
                        v->active = 0; v->keyed = 0; v->ended = 1;
                        goto out;
                    }
                    voice_decode_block(v);
                }
                cur = v->buf[v->pos++];
            }
            env -= RELEASE_STEP;
            if (env <= 0) { env = 0; v->active = 0; break; }
            s = prev + (((cur - prev) * (int32_t)(frac >> 1)) >> 15);
            s = (s * env) >> 15;
            m[0] += (s * v->vol_l) >> 14;
            m[1] += (s * v->vol_r) >> 14;
        }
        v->env = env;
    }
out:
    v->frac = frac;
    v->prev = (int16_t)prev;
    v->cur = (int16_t)cur;
}

/* Movie sound (nds_fmv.c): PCM at the output rate. */
#define MOVIE_RING 8192   /* stereo samples, 372 ms */
static int16_t movie_ring[2 * MOVIE_RING];
static volatile uint32_t movie_wr, movie_rd;
static volatile int movie_on;
volatile uint32_t nds_spu_movie_dry;

void nds_spu_movie_start(void)
{
    movie_on = 0;
    movie_wr = movie_rd = nds_spu_movie_dry = 0;
    movie_on = 1;
}
void nds_spu_movie_stop(void) { movie_on = 0; }
int nds_spu_movie_space(void) { return (int)(MOVIE_RING - (movie_wr - movie_rd)); }
int nds_spu_movie_pos(void) { return (int)movie_rd; }

ITCM_CODE static void movie_mix(int n)
{
    uint32_t rd = movie_rd, have = movie_wr - rd;
    int i, vol = movie_vol();
    if ((uint32_t)n > have) { if (rd) nds_spu_movie_dry++; n = (int)have; }
    for (i = 0; i < n; i++, rd++) {
        const int16_t *s = &movie_ring[2 * (rd & (MOVIE_RING - 1))];
        mix[2 * i] += (s[0] * vol) >> 8;
        mix[2 * i + 1] += (s[1] * vol) >> 8;
    }
    movie_rd = rd;
}

void nds_spu_movie_push(const int16_t *pcm, int samples)
{
    uint32_t w = movie_wr & (MOVIE_RING - 1), first = MOVIE_RING - w;
    if (nds_spu_movie_space() < samples) return;
    if (first > (uint32_t)samples) first = (uint32_t)samples;
    memcpy(&movie_ring[2 * w], pcm, first * 4);
    memcpy(movie_ring, pcm + 2 * first, ((uint32_t)samples - first) * 4);
    movie_wr += (uint32_t)samples;
}

ITCM_CODE static mm_word spu_stream_fill(mm_word length, mm_addr dest, mm_stream_formats format)
{
    int16_t *out = (int16_t *)dest;
    mm_word done = 0;
#if NDS_SPU_DEBUG
    uint16_t t0 = TIMER_DATA(3);   /* includes IRQs taken during the mix */
    int32_t peak = met_peak;
#endif
    (void)format;
    while (done < length) {
        int n = (int)(length - done), i, k;
        if (n > MIX_CHUNK) n = MIX_CHUNK;
        memset(mix, 0, (size_t)n * 2 * sizeof(int32_t));
        for (k = 0; k < NVOICES; k++)
            if (voices[k].active) mix_voice(&voices[k], n);
        if (movie_on) movie_mix(n);
        for (i = 0; i < n; i++) {
            int32_t l = (mix[2 * i] * master_l) >> 14, r = (mix[2 * i + 1] * master_r) >> 14;
            if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
            if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
#if NDS_SPU_DEBUG
            if (l > peak) peak = l;
            *(int16_t *)&spu_ram[CAP_BASE + ((nds_spu_cap_pos++ & 0x7fff) << 1)] = (int16_t)((l + r) >> 1);
#endif
            *out++ = (int16_t)l;
            *out++ = (int16_t)r;
        }
        done += (mm_word)n;
    }
#if NDS_SPU_DEBUG
    met_samples += length;
    met_peak = peak;
    met_fill += (uint16_t)(TIMER_DATA(3) - t0);
#endif
    return length;
}

void nds_spu_init(void)
{
    mm_stream st;
    if (spu_started) return;
#if NDS_SPU_DEBUG
    TIMER_DATA(3) = 0;
    TIMER_CR(3) = TIMER_ENABLE | TIMER_DIV_64;
#endif
    mmInitNoSoundbank();
    memset(&st, 0, sizeof st);
    st.sampling_rate = OUT_RATE;
    st.buffer_length = OUT_BUF;
    st.callback = spu_stream_fill;
    st.format = MM_STREAM_16BIT_STEREO;
    st.timer = MM_TIMER2;
    st.manual = 1;
    mmStreamOpen(&st);
    spu_started = 1;
}

/* Tops up the Maxmod buffer. Never runs twice at once: the timer interrupt can land on the main thread's call
 * from SPU_LEAVE. */
static void spu_mix_now(void)
{
    static unsigned int last_ms;
    unsigned int now;
    uint16_t t0;
    int irq = enterCriticalSection();
    if (spu_busy || !spu_started) { leaveCriticalSection(irq); return; }
    spu_busy = 1;
    spu_pending = 0;
    leaveCriticalSection(irq);
    now = nds_platform_ms();
    if (last_ms) {
        uint32_t gap = now - last_ms;
        if (gap > nds_spu_gap_ms) nds_spu_gap_ms = gap;
        if (gap > OUT_BUF * 1000u / OUT_RATE) nds_spu_underruns++;
    }
    last_ms = now;
    t0 = NDS_TICKS();
    mmStreamUpdate();
    nds_spu_ticks += (uint16_t)(NDS_TICKS() - t0);
    spu_busy = 0;
}

/* From the 1 ms timer interrupt. */
void nds_spu_tick(void)
{
    static int n;
    if (++n < SPU_TICK_MS || !spu_started) return;
    if (spu_busy) return;
    n = 0;
    if (spu_lock) { spu_pending = 1; return; }
    REG_IME = 1;
    spu_mix_now();
    REG_IME = 0;
}

/* Called from PSX_IrqPoll: the debug meter only, mixing is interrupt driven. */
void nds_spu_update(void)
{
#if NDS_SPU_DEBUG
    uint16_t t0;
    unsigned int now;
    int i, act = 0;
    if (!spu_started) return;
    t0 = TIMER_DATA(3);
    met_ticks += (uint16_t)(TIMER_DATA(3) - t0);
    for (i = 0; i < NVOICES; i++) act += voices[i].active;
    if ((uint32_t)act > met_maxact) met_maxact = (uint32_t)act;
    now = nds_platform_ms();
    if (now >= met_next_ms) {
        char b[128];
        /* timer 3: 33.513982 MHz / 64 = 523656 Hz; shares of one ARM9 over 5 s. nds_debug_puts formats: no percent */
        snprintf(b, sizeof b, "[snd] mixed=%lu peak=%ld maxact=%lu keyons=%lu upd=%lu.%lupc mix=%lu.%lupc",
                 (unsigned long)met_samples, (long)met_peak, (unsigned long)met_maxact, (unsigned long)met_keyons,
                 (unsigned long)(met_ticks / 26183), (unsigned long)(met_ticks / 2618 % 10),
                 (unsigned long)(met_fill / 26183), (unsigned long)(met_fill / 2618 % 10));
        nds_debug_puts(b);
        met_fill = met_samples = met_ticks = met_keyons = met_maxact = 0;
        met_peak = 0;
        met_next_ms = now + 5000;
    }
#else
#endif
}

/* ------------------------------------------------------------------------------------------------- SPU RAM */
static unsigned int spu_alloc_ptr = 0x1010;

void SpuInit(void) { nds_spu_init(); }
int SpuInitMalloc(int num, char *top) { (void)top; spu_alloc_ptr = 0x1010; return num; }
int SpuMalloc(int size)
{
    unsigned int addr;
    int aligned = (size + 15) & ~15;
    if (aligned < 16) aligned = 16;
    if (spu_alloc_ptr + (unsigned int)aligned > 0x70000U) spu_alloc_ptr = 0x1010;
    addr = spu_alloc_ptr;
    spu_alloc_ptr += (unsigned int)aligned;
    return (int)addr;
}
void SpuFree(unsigned int addr) { (void)addr; }
int SpuSetTransferMode(int mode) { return mode; }
unsigned int SpuSetTransferStartAddr(unsigned int addr) { xfer_addr = addr & (SPU_RAM_BYTES - 1); return addr; }
unsigned int SpuWrite(unsigned char *addr, unsigned int size)
{
    unsigned int n = size;
    if (xfer_addr + n > SPU_RAM_BYTES) n = SPU_RAM_BYTES - xfer_addr;
    SPU_ENTER();
    if (addr) memcpy(&spu_ram[xfer_addr], addr, n);
    SPU_LEAVE();
    xfer_addr = (xfer_addr + n) & (SPU_RAM_BYTES - 1);
    return size;
}
unsigned int SpuWrite0(unsigned int size)
{
    unsigned int n = size;
    if (xfer_addr + n > SPU_RAM_BYTES) n = SPU_RAM_BYTES - xfer_addr;
    SPU_ENTER();
    memset(&spu_ram[xfer_addr], 0, n);
    SPU_LEAVE();
    xfer_addr = (xfer_addr + n) & (SPU_RAM_BYTES - 1);
    return size;
}
int SpuIsTransferCompleted(int flag) { (void)flag; return 1; }

/* ------------------------------------------------------------------------------------------------- voices */
static int32_t spu_vol(short v)
{
    /* Fixed volume, 15-bit signed; negative plays phase-inverted. The game leaves a paused stream at -1, which is
     * silence: it must not be taken for a sweep mode (bit 15) and played at full volume. Sweeps are not used. */
    int32_t s = (int32_t)(int16_t)((uint16_t)v << 1) >> 1;
    if (s > 0x3fff) s = 0x3fff;
    if (s < -0x3fff) s = -0x3fff;
    return s;
}

void SpuSetCommonAttr(SpuCommonAttr *attr)
{
    if (!attr) return;
    if (attr->mask & SPU_COMMON_MVOLL) master_l = spu_vol(attr->mvol.left);
    if (attr->mask & SPU_COMMON_MVOLR) master_r = spu_vol(attr->mvol.right);
}

void SpuSetVoiceAttr(SpuVoiceAttr *a)
{
    int i;
    if (!a) return;
    SPU_ENTER();
    for (i = 0; i < NVOICES; i++) {
        Voice *v = &voices[i];
        if (!(a->voice & (1u << i))) continue;
        if (a->mask & SPU_VOICE_VOLL) v->vol_l = spu_vol(a->volume.left);
        if (a->mask & SPU_VOICE_VOLR) v->vol_r = spu_vol(a->volume.right);
        if (a->mask & SPU_VOICE_PITCH) {
            v->pitch = a->pitch;
            v->step = (uint32_t)(((uint64_t)a->pitch * 44100u << 4) / OUT_RATE);
        }
        if (a->mask & SPU_VOICE_WDSA) v->start = a->addr & (SPU_RAM_BYTES - 16);
        if (a->mask & SPU_VOICE_LSAX) v->loop = a->loop_addr & (SPU_RAM_BYTES - 16);
    }
    SPU_LEAVE();
}

void SpuSetKey(int on_off, unsigned int voice_bit)
{
    int i;
    SPU_ENTER();
    for (i = 0; i < NVOICES; i++) {
        Voice *v = &voices[i];
        if (!(voice_bit & (1u << i))) continue;
        if (on_off == SPU_ON) {
            v->addr = v->start;
            if (!v->loop) v->loop = v->start;   /* keep the repeat address across key on (PsyCross patch 0010): the
                                                 * stream voices key on mid-ring and must wrap to the ring start */
            v->s1 = v->s2 = 0;
            v->pos = 28;
            v->frac = 0;
            v->prev = v->cur = 0;
            v->env = 0x7fff;
            v->played = 0;
            v->last_block = 0;
            v->releasing = 0;
            v->ended = 0;
            v->keyed = 1;
            v->active = 1;
#if NDS_SPU_DEBUG
            met_keyons++;
#endif
        } else if (v->active) {
            v->keyed = 0;
            v->releasing = 1;
        } else {
            v->keyed = 0;
        }
    }
    SPU_LEAVE();
}

void SpuSetKeyOnWithAttr(SpuVoiceAttr *attr)
{
    if (!attr) return;
    SPU_ENTER();
    SpuSetVoiceAttr(attr);
    SpuSetKey(SPU_ON, attr->voice);
    SPU_LEAVE();
}

/* 1 = keyed on with sound (SPU_ON), 2 = released and still sounding, 0 = off. The game only tests for 1. */
void SpuGetAllKeysStatus(char *status)
{
    int i;
    if (!status) return;
    for (i = 0; i < NVOICES; i++)
        status[i] = (char)(voices[i].keyed && voices[i].active ? 1 : voices[i].active ? 2 : 0);
}

int SpuReserveReverbWorkArea(int on_off) { (void)on_off; return 1; }
int SpuSetReverb(int on_off) { (void)on_off; return 0; }
int SpuSetReverbDepth(SpuReverbAttr *attr) { (void)attr; return 0; }
int SpuSetReverbModeParam(SpuReverbAttr *attr) { (void)attr; return 0; }
unsigned int SpuSetReverbVoice(int on_off, unsigned int voice_bit) { (void)on_off; (void)voice_bit; return 0; }

/* Stream voices (music, speech): stream.cpp follows its ring buffer with these. */
int PsyX_SPUAL_IsVoiceEnded(int idx)
{
    if (idx < 0 || idx >= NVOICES) return 0;
    return !voices[idx].active && voices[idx].ended;
}
int PsyX_SPUAL_GetPlayedBytes(int idx)
{
    if (idx < 0 || idx >= NVOICES) return 0;
    return (int)voices[idx].played;
}
