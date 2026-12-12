/* port_spin.h -- PORT_SPIN(): body of busy-wait loops that, on the PSX, are released by an interrupt
 * (vblank callback, DrawSync callback, CD ready, timer tick). The host has no preemption, so the loop
 * pumps the emulated interrupts itself (platform/sdk_shim.c PSX_SpinPoll). */
#ifndef PORT_SPIN_H
#define PORT_SPIN_H
#ifdef __cplusplus
extern "C" {
#endif
void PSX_IrqPoll(void);    /* deliver timer/CD "interrupts" (cheap, safe anywhere) */
void PSX_SpinPoll(int site);   /* PSX_IrqPoll + DrawSync callback; only from spin loops (site = __LINE__) */
#ifdef __cplusplus
}
#endif
#define PORT_SPIN() PSX_SpinPoll(__LINE__)
#endif
