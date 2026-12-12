#ifndef PSXSRC_SYSOBJ_H
#define PSXSRC_SYSOBJ_H
/* SYSOBJ.CPP — Climax system object base (SYM: struct SysObj, size 4). */
#ifdef DIABLO_PORT   /* wasm32: operator new must take size_t (unsigned long there); the PSX used int */
typedef unsigned long PSX_NEWSZ;
#else
typedef int PSX_NEWSZ;
#endif
struct SysObj {
    long MemHnd;   /* +0x00 (SYM) */
    static long NewHnd;

    SysObj();
    void *operator new(PSX_NEWSZ Amount);
    void *operator new(PSX_NEWSZ Amount, unsigned long RamID);   /* allocates and locks a GAL block of that RamID */
    void operator delete(void *ptr);
};
#endif
