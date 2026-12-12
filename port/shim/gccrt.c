/* port/shim/gccrt.c -- runtime helpers that the retail gcc 2.7.2 / SN toolchain supplied and that the
 * host compiler does not:
 *   __builtin_new / __builtin_delete / __builtin_vec_new / __builtin_vec_delete   gcc 2.x C++ allocation helpers
 *   __pure_virtual                                                               gcc 2.x pure virtual stub
 * NOT provided (not needed on wasm32): __divdi3 and friends (wasm has native i64 divide; clang lowers
 * `long long` division inline), __main/__do_global_dtors (the host runs static constructors itself),
 * memcpy/memset/strcpy/strcat/strchr/strrchr/abs/setjmp/longjmp (host libc; REPLACE.MIP).
 * The recon C++ source never names these (only the retail machine code did), so they exist for
 * completeness and cost nothing when unreferenced.  They forward to the C++ global operators by their
 * Itanium wasm32 mangled names (size_t == unsigned int on wasm32). */
#include <stdlib.h>

extern void *_Znwj(unsigned int);        /* operator new(size_t)        */
extern void *_Znaj(unsigned int);        /* operator new[](size_t)      */
extern void _ZdlPv(void *);              /* operator delete(void *)     */
extern void _ZdaPv(void *);              /* operator delete[](void *)   */

void *__builtin_new(unsigned long size) { return _Znwj((unsigned int)size); }
void *__builtin_vec_new(unsigned long size) { return _Znaj((unsigned int)size); }
void __builtin_delete(void *p) { if (p) _ZdlPv(p); }
void __builtin_vec_delete(void *p) { if (p) _ZdaPv(p); }
void __pure_virtual(void) { abort(); }
