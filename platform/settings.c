/* platform/settings.c -- port enhancements and display options, persisted as one small text file in the hostfs
 * store (config/enhancements.cfg: "key=value" lines), so the same file works for the IDBFS store in the browser
 * and later for the SD card on the DS. The game reads/writes the globals below through the recon options menu
 * (psxsrc/options.cpp, "ENHANCEMENTS" submenu); adding an option is: one global here, one line in
 * port_settings_table, one entry in the menu table in options.cpp. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hostfs.h"

extern void PsyX_SetGamma(float gamma);   /* PsyCross patch 0008: final present post-process */
#ifdef __NDS__
extern void nds_gpu_set_gamma(int step);
#endif

int port_enh_run_in_town = 0;   /* 1 = walk faster in town only (vanilla: 0) */
int port_gamma_step = 2;        /* index into port_gamma_values; 2 = 1.0 = the original output */
#ifdef __NDS__
int port_btn_icons = 1;         /* 0 = PSX button icons, 1 = ABXY (NDS) button icons */
#else
int port_btn_icons = 0;         /* 0 = PSX button icons, 1 = ABXY (NDS) button icons */
#endif
int port_enh_auto_gold = 1;     /* 1 = automatically pick up gold when standing on/walking over it (default on) */
#ifdef __NDS__
int port_menu_trans = 1;        /* dialog/menu stone backgrounds drawn translucent (DS GX only); always on */
#else
int port_menu_trans = 0;        /* PS1 blending keeps them opaque; the option has no effect here */
#endif

#ifndef __NDS__   /* the DS uses lookup tables for the same values (nds_gpu.c) */
static const float port_gamma_values[] = { 0.70f, 0.85f, 1.00f, 1.15f, 1.30f, 1.50f };
#endif
#define GAMMA_STEPS 6
int port_gamma_steps(void) { return GAMMA_STEPS; }
const char *port_gamma_label(int step)
{
    static const char *labels[GAMMA_STEPS] = { "0.70", "0.85", "1.00", "1.15", "1.30", "1.50" };
    return (step >= 0 && step < GAMMA_STEPS) ? labels[step] : "1.00";
}

/* "auto_gold_pickup" was "auto_gold" while the default was off: old files always carry auto_gold=0, so it is ignored. */
static struct { const char *key; int *var; int lo, hi; } port_settings_table[] = {
    { "run_in_town", &port_enh_run_in_town, 0, 1 },
    { "gamma", &port_gamma_step, 0, GAMMA_STEPS - 1 },
    { "buttons", &port_btn_icons, 0, 1 },
    { "auto_gold_pickup", &port_enh_auto_gold, 0, 1 },
};
#define NSET ((int)(sizeof port_settings_table / sizeof port_settings_table[0]))

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
/* Debug: ?gamma=<step> in the page URL overrides the stored gamma step for this run (not saved). -1 = not given. */
EM_JS(int, port_url_gamma, (void), { var m = /[?&]gamma=([0-9]+)/.exec(location.search); return m ? parseInt(m[1], 10) : -1; });
#endif

void port_apply_settings(void)
{
    if (port_gamma_step < 0 || port_gamma_step >= GAMMA_STEPS) port_gamma_step = 2;
#ifdef __EMSCRIPTEN__
    PsyX_SetGamma(1.0f);
    EM_ASM({ if (window.__diabloSetGamma) window.__diabloSetGamma($0); }, (double)port_gamma_values[port_gamma_step]);
#elif defined(__NDS__)
    nds_gpu_set_gamma(port_gamma_step);   /* palette and vertex colour lookup in nds_gpu.c */
#else
    PsyX_SetGamma(port_gamma_values[port_gamma_step]);
#endif
}

/* Parses "key=value" lines into the settings; unknown keys and out of range values are skipped. Modifies text. */
static void settings_parse(char *text)
{
    char *line, *save;
    for (line = strtok_r(text, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
        char *eq = strchr(line, '=');
        int i;
        if (!eq) continue;
        *eq = 0;
        for (i = 0; i < NSET; i++)
            if (!strcmp(line, port_settings_table[i].key)) {
                int v = atoi(eq + 1);
                if (v >= port_settings_table[i].lo && v <= port_settings_table[i].hi) *port_settings_table[i].var = v;
            }
    }
}

#define SETTINGS_TEXT_MAX 256
static int settings_format(char *buf)
{
    int i, n = 0;
    for (i = 0; i < NSET; i++)
        n += snprintf(buf + n, SETTINGS_TEXT_MAX - n, "%s=%d\n", port_settings_table[i].key, *port_settings_table[i].var);
    return n;
}

void port_settings_load(void)
{
    unsigned char *data;
    long size;
    if (hostfs_get("config", "enhancements.cfg", &data, &size) == 0) {
        char text[SETTINGS_TEXT_MAX];
        if (size > SETTINGS_TEXT_MAX - 1) size = SETTINGS_TEXT_MAX - 1;
        memcpy(text, data, size);
        text[size] = 0;
        free(data);
        settings_parse(text);
    }
#ifdef __EMSCRIPTEN__
    if (port_url_gamma() >= 0) port_gamma_step = port_url_gamma();
#endif
    port_apply_settings();
    printf("[settings] run_in_town=%d gamma_step=%d buttons=%d auto_gold=%d\n",
           port_enh_run_in_town, port_gamma_step, port_btn_icons, port_enh_auto_gold);
}

/* Called by the menu after any change: apply and write the file. */
void port_settings_changed(void)
{
    char buf[SETTINGS_TEXT_MAX];
    int n = settings_format(buf);
    if (hostfs_put("config", "enhancements.cfg", buf, n) != 0) printf("[settings] could not write enhancements.cfg\n");
    port_apply_settings();
}

/* The game's own options file (Save Options / Load Options) carries the enhancements after its last field, as
 * "ENH1" + the same text + NUL. Options files from before this have something else there and change nothing. */
int port_settings_export(unsigned char *out)
{
    memcpy(out, "ENH1", 4);
    return 4 + settings_format((char *)out + 4) + 1;
}

void port_settings_import(const unsigned char *in)
{
    char text[SETTINGS_TEXT_MAX];
    if (memcmp(in, "ENH1", 4) != 0) return;
    memcpy(text, in + 4, sizeof text - 1);
    text[sizeof text - 1] = 0;
    settings_parse(text);
    port_settings_changed();
}
