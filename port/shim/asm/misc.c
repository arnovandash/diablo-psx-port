/* port/shim/asm/misc.c -- the remaining small assembly files of recon/:
 *   psxsrc/gp.s       SaveGP / ReloadGP / SetGP  ($gp juggling for interrupt callbacks; meaningless on a host)
 *   glibdev/source/psx/gsysasm.s  FirstFreeByte / hahha (the first free RAM byte; see PORT work RAM below)
 *   psxsrc/lnkopt.s   OPT_* link option words        psxsrc/overinfo.s  OVR_* overlay descriptors
 *   psxsrc/boot.s, map.s  (nothing: boot vector / empty placeholder; no replacement needed)
 */
#include "../hw.h"

/* ---- gp.s ---------------------------------------------------------------------------------------
 * There is no gp register on the host; these must be harmless no-ops. ReloadGP returned the previous
 * $gp in $v0; callers ignore it. */
void SaveGP(void) {}
int ReloadGP(void) { return 0; }
void SetGP(unsigned int value) { (void)value; }

/* ---- work RAM ------------------------------------------------------------------------------------
 * The PSX build hands everything between the end of the image (FirstFreeByte) and the stack to the GAL
 * allocator (~633 KB at retail).  The port gives GAL a static arena; its size can be overridden with
 * -DPORT_WORK_RAM_BYTES=...  (default 16 MB, zero cost until touched). */
#ifndef PORT_WORK_RAM_BYTES
#define PORT_WORK_RAM_BYTES (16u * 1024u * 1024u)
#endif
unsigned char port_work_ram[PORT_WORK_RAM_BYTES] __attribute__((aligned(16)));
const unsigned long port_work_ram_size = PORT_WORK_RAM_BYTES;

/* ---- lnkopt.s -------------------------------------------------------------------------------------
 * C++ view (psxsrc/mem.cpp): LNK_OPTS { RamSize, StackSize, OrgAddress, FreeMemAddress, FreeMemSize,
 * FileSystem, DevKit, NoQuests } at OPT_LinkerOpts, while OPT_FreeMemStart / OPT_FreeMemSize are
 * declared as separate externs that aliased the struct members in the original object. On the host
 * they are three separate objects holding the same values (nothing writes them).
 * Retail values: LNK_RamSize 2 (MB), LNK_StackSize 0x1800, LNK_OrgAddress 0x80010000, FileSys 1, DevKit 1,
 * NoQuests 0.  RamSize stays 2 MB (informational); FreeMem* describe the port arena instead. */
struct port_lnk_opts {
    unsigned long RamSize, StackSize;
    void *OrgAddress, *FreeMemAddress;
    unsigned long FreeMemSize, FileSystem, DevKit, NoQuests;
};
struct port_lnk_opts OPT_LinkerOpts = { 2ul * 1048576ul, 0x1800ul, (void *)0x80010000, port_work_ram,
                                        PORT_WORK_RAM_BYTES, 1ul, 1ul, 0ul };
int OPT_FileSystem = 1;   /* 1 = CD file system (CdIO), 0 = dev-kit PC link */
int OPT_DevKit = 1;
int OPT_NoQuests = 0;
void *OPT_FreeMemStart = port_work_ram;
unsigned long OPT_FreeMemSize = PORT_WORK_RAM_BYTES;

/* ---- overinfo.s -------------------------------------------------------------------------------------
 * Overlay load addresses/sizes. There are no overlays on the host (all code is linked in); the words are
 * kept as zero so that overlay.cpp's static Overlay records are well formed, and the OVR_Load* functions
 * must be turned into no-ops on the C++ side (list in the report). */
unsigned char *OVR_LoadAddress;
unsigned char *OVR_FrontEndAddress, *OVR_PregameAddress, *OVR_GameAddress, *OVR_MemCardAddress, *OVR_FmvAddress;
int OVR_FrontEndSize, OVR_PregameSize, OVR_GameSize, OVR_MemCardSize, OVR_FmvSize;
