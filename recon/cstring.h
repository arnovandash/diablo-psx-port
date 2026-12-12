#ifndef DIABPSX_CSTRING_H
#define DIABPSX_CSTRING_H
/* libc (PsyQ LIBC) string functions used by the game. */
#ifdef DIABLO_PORT
#include <string.h>   /* wasm32 libc: size_t is unsigned long, so do not redeclare it */
#else
#ifdef __cplusplus
extern "C" {
#endif
typedef unsigned int size_t;
char *strcpy(char *dst, const char *src);
char *strcat(char *dst, const char *src);
size_t strlen(const char *s);
#ifdef __cplusplus
}
#endif
#endif
#endif
