/* platform/vcd/vcd.h -- virtual CD-ROM drive: libcd API on top of extracted disc files addressed by LBA. */
#ifndef VCD_H
#define VCD_H
#ifdef __cplusplus
extern "C" {
#endif

/* Called from every "interrupt point" (VSync, gettick, CD spin loops): delivers pending sync and sector-ready
 * callbacks as the real drive's interrupts would. Re-entrancy safe (does nothing when already inside). */
void vcd_poll(void);

/* Read one raw 2352-byte sector image (sync + header + subheader + 2048 data + EDC/ECC) for absolute MSF
 * sector `abs` (= LBA + 150). Returns 0 if beyond the disc. Backend hook for lazy fetching lives in vcd.c. */
int vcd_read_sector(int abs_sector, unsigned char *dst2352);

extern int vcd_sectors_per_second;   /* simulated drive throughput, default 2400 (16x) */

#ifdef __cplusplus
}
#endif
#endif
