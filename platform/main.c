/* platform/main.c -- host entry point: bring up PsyCross (window/GL/audio), the virtual CD, then run the game's
 * own start-up (GLIB_Main -> GSYS/GAL/TICK -> AppMain), which never returns. */
#include <stdio.h>
#include <PsyX/PsyX_public.h>
#include <libetc.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#include "vcd/vcd.h"
#include "hostfs.h"

extern void GLIB_Main(void);   /* recon/glibdev/source/gmain.c (the PSX `main`) */
extern int CdInit(void);
extern void port_settings_load(void);   /* platform/settings.c */
extern void PsyX_SPUAL_SetTrace(unsigned int voice_mask);
extern unsigned char port_work_ram[];
extern const unsigned long port_work_ram_size;
extern int port_nds_font;   /* platform/nds_font.c */

int port_play_fmv;   /* 1 = run the game's FMV player (not working yet); see ?fmv=1 handling below */

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    printf("[boot] diablo-psx-port wasm32\n");
    printf("[boot] work ram %p..%p (PSX primitive tags hold 24-bit addresses: must stay below 0x1000000)\n", (void *)port_work_ram, (void *)(port_work_ram + port_work_ram_size));
    hostfs_init();   /* saves: load the persistent store before the game starts */
    int win_w = 640, win_h = 480;
#ifdef __EMSCRIPTEN__
    win_w = EM_ASM_INT({ return (window.__diabloDisplay && window.__diabloDisplay.w) || 640; });
    win_h = EM_ASM_INT({ return (window.__diabloDisplay && window.__diabloDisplay.h) || 480; });
    port_nds_font = EM_ASM_INT({ return (window.__diabloDisplay && window.__diabloDisplay.ndsFont) ? 1 : 0; });
    if (win_w < 64 || win_w > 3840) win_w = 640;
    if (win_h < 64 || win_h > 3840) win_h = 480;
#endif
    printf("[boot] display %dx%d nds_font=%d\n", win_w, win_h, port_nds_font);
    PsyX_Initialise("Diablo", win_w, win_h, 0);   /* the 320x240 PSX display is scaled to this canvas */
#ifdef __EMSCRIPTEN__
    EM_ASM({ if (window.__diabloApplyScale) window.__diabloApplyScale(); });
#endif
    /* On Emscripten the vblank counter only runs once SetVideoMode installs the timer loop, and the game calls
     * VSync(0) twice before its own SetVideoMode(0) (VID_OpenModule). */
    SetVideoMode(MODE_NTSC);
    PsyX_SPUAL_SetTrace(0x3);   /* log key on/off, underruns and ends of the stream voices 0 and 1 */
    port_settings_load();   /* enhancements and gamma (needs the GL context for the gamma uniform to apply: stored, applied on first present) */
    CdInit();
    GLIB_Main();
    return 0;
}
