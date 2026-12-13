/* platform/main.c -- host entry point: bring up PsyCross (window/GL/audio), the virtual CD, then run the game's
 * own start-up (GLIB_Main -> GSYS/GAL/TICK -> AppMain), which never returns. */
#include <stdio.h>
#include <PsyX/PsyX_public.h>
#include <libetc.h>
#include "vcd/vcd.h"
#include "hostfs.h"

extern void GLIB_Main(void);   /* recon/glibdev/source/gmain.c (the PSX `main`) */
extern int CdInit(void);
extern void port_settings_load(void);   /* platform/settings.c */
extern void PsyX_SPUAL_SetTrace(unsigned int voice_mask);
extern unsigned char port_work_ram[];
extern const unsigned long port_work_ram_size;

int port_play_fmv;   /* 1 = run the game's FMV player (not working yet); see ?fmv=1 handling below */

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    printf("[boot] diablo-psx-port wasm32\n");
    printf("[boot] work ram %p..%p (PSX primitive tags hold 24-bit addresses: must stay below 0x1000000)\n", (void *)port_work_ram, (void *)(port_work_ram + port_work_ram_size));
    hostfs_init();   /* saves: load the persistent store before the game starts */
    PsyX_Initialise("Diablo", 640, 480, 0);   /* the 320x240 PSX display is scaled to this canvas */
    /* On Emscripten the vblank counter only runs once SetVideoMode installs the timer loop, and the game calls
     * VSync(0) twice before its own SetVideoMode(0) (VID_OpenModule). */
    SetVideoMode(MODE_NTSC);
    PsyX_SPUAL_SetTrace(0x3);   /* log key on/off, underruns and ends of the stream voices 0 and 1 */
    port_settings_load();   /* enhancements and gamma (needs the GL context for the gamma uniform to apply: stored, applied on first present) */
    CdInit();
    GLIB_Main();
    return 0;
}
