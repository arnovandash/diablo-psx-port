/* EACPSXZ SAVEGP -- interrupt-context global-pointer swap. */
#define LIBTEXT __attribute__((section(".text.lib")))
#ifdef DIABLO_PORT
/* No $gp on the host: the global-pointer swap is meaningless; keep the entry points as no-ops. */
#define EAC_GP_READ()    0u
#define EAC_GP_WRITE(v)  ((void)(v))
static unsigned int saved_gp = 0;
#else
register unsigned int eac_gp __asm__("$28");
register unsigned int eac_zero __asm__("$0");
static unsigned int saved_gp = 0;   /* retail MAP has no name for this word: file-local */
#define EAC_GP_READ()    eac_gp
#define EAC_GP_WRITE(v)  (eac_gp = (v))
#endif

void initgp(void) LIBTEXT;
void savegp(unsigned int *out) LIBTEXT;
void restoregp(unsigned int value) LIBTEXT;

void initgp(void)
{
    saved_gp = EAC_GP_READ();
}

void savegp(unsigned int *out)
{
    *out = EAC_GP_READ();
    EAC_GP_WRITE(saved_gp);
}

void restoregp(unsigned int value)
{
#ifdef DIABLO_PORT
    (void)value;
#else
    eac_gp = eac_zero | value;
#endif
}
