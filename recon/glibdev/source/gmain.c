/* GMAIN.C -- Climax GLIBDEV bootstrap. Retail body/SYM authority:
 * C:\DIABPSX\GLIBDEV\SOURCE\GMAIN.C @0x80020E04. */
#ifdef DIABLO_PORT
extern int GSYS_InitMachine(void);   /* returns BOOL (the PSX build ignored it as void) */
#else
extern void GSYS_InitMachine(void);
#endif
extern void GAL_InitModule(void);
extern void TICK_InitModule(void);
extern void GU_InitModule(void);
extern void AppMain(void);

#ifdef DIABLO_PORT
/* Host: the platform main() calls this instead of the PSX `main` (which never returns). */
void GLIB_Main(void)
#else
void main(void) __attribute__((section(".text.lib")));

void main(void)
#endif
{
    GSYS_InitMachine();
    GAL_InitModule();
    TICK_InitModule();
    GU_InitModule();
    AppMain();
#ifndef DIABLO_PORT
    for (;;) {
    }
#endif
}
