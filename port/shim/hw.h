/* port/shim/hw.h -- host replacements for PSX hardware register accesses found in the C layers.
 * Everything that the original code did by touching a memory-mapped address is a call here, so the
 * platform layer can later swap the stubs in hw_stub.c for real implementations.
 *
 * Original sites (see port/shim/hw_stub.c for the stub behaviour):
 *   eaclib/getcycle.c   root counter 1 current value (0x1F801110) and I_STAT (0x1F801070), T1_MODE (0x1F801114)
 *   eaclib/ddx.c        dev-kit parallel link at 0x1F060000 and `break 0` debugger trap (replaced, see ddx_posix.c)
 *   psxsrc/mem.cpp:110  PsxFastMem.Mem = (void *)0x1F800000   (C++, see PSX_SCRATCHPAD)
 *   psxsrc/block.cpp    (CachedInfoList *)0x1F800000 x7, SetSp(0x1F8003F0) (C++)
 */
#ifndef PORT_SHIM_HW_H
#define PORT_SHIM_HW_H

#ifdef __cplusplus
extern "C" {
#endif

/* ---- scratchpad (D-cache RAM, 0x1F800000..0x1F8003FF on the PSX) ---------------------------------
 * A 1 KB, 16-byte aligned buffer. C and C++ code that used the literal 0x1F800000 should use
 * PSX_SCRATCHPAD (void *) instead, and 0x1F8003F0 (the scratchpad stack top) PSX_SCRATCHPAD_STACK_TOP.
 * NOTE for C++ sites: the original stored 24-bit pointers into the pad (CachedInfoList), which are
 * not valid on a host; they must be converted to offsets or full pointers. */
extern unsigned char psx_scratchpad[1024];
#define PSX_SCRATCHPAD_BASE_ADDR 0x1F800000u
#define PSX_SCRATCHPAD_SIZE      1024
#define PSX_SCRATCHPAD           ((void *)psx_scratchpad)
#define PSX_SCRATCHPAD_STACK_TOP ((void *)(psx_scratchpad + 0x3F0))
/* Translate a literal PSX scratchpad address (0x1F800000+off) into the host buffer. */
#define PSX_SCRATCHPAD_AT(addr)  ((void *)(psx_scratchpad + ((unsigned)(addr) - PSX_SCRATCHPAD_BASE_ADDR)))

/* ---- GAL work RAM (replaces FirstFreeByte .. stack top of the PSX image) ---------------------------
 * Static arena handed to GSYS/GAL (defined in asm/misc.c; size from -DPORT_WORK_RAM_BYTES, default 16 MB). */
extern unsigned char port_work_ram[];
extern const unsigned long port_work_ram_size;

/* ---- root counter 1 (hblank clocked, mode 0x258) ---------------------------------------------------
 * Ticks at the NTSC hblank rate (HW_RCNT1_HZ). hw_rcnt1_ticks() is the free-running 32 bit total;
 * hw_rcnt1_value() is its low 16 bits (what T1_COUNT would read). */
#define HW_RCNT1_HZ 15734.0
unsigned int hw_rcnt1_ticks(void);
unsigned int hw_rcnt1_value(void);
/* I_STAT as read by getcycle(): bit 0x20 (IRQ5, counter 1) set when a 16 bit wrap is pending.
 * The stub never raises it (the 32 bit total above already contains the wrap). */
unsigned int hw_irq_stat(void);
/* T1_MODE write (0x1F801114); a no-op in the stub. */
void hw_rcnt1_set_mode(unsigned int mode);

/* Debugger break (`break 0`/`break 1024`). code is the break immediate. No-op in the stub. */
void hw_debug_break(int code);

#ifdef __cplusplus
}
#endif
#endif
