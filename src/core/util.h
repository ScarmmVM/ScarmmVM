/* Small freestanding helpers (the RISC OS build has no C library). */
#ifndef UTIL_H
#define UTIL_H

#include "types.h"

#ifdef SCARM_FREESTANDING
void *memcpy(void *d, const void *s, unsigned long n);
void *memset(void *d, int c, unsigned long n);
void *memmove(void *d, const void *s, unsigned long n);
int   memcmp(const void *a, const void *b, unsigned long n);
unsigned long strlen(const char *s);
#else
#include <string.h>
#endif

/* Minimal formatter: %d %u %x %s %c, with optional width (e.g. %4x, %04x). */
int  fmt(char *buf, int size, const char *f, ...);
void logf_(const char *f, ...);
void fatalf(const char *f, ...);

#define LOG(...)   logf_(__VA_ARGS__)
#define FATAL(...) fatalf(__VA_ARGS__)

#endif
