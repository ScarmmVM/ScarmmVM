#ifndef TYPES_H
#define TYPES_H

typedef unsigned char  u8;
typedef signed char    s8;
typedef unsigned short u16;
typedef signed short   s16;
typedef unsigned int   u32;
typedef signed int     s32;

#ifndef NULL
#define NULL ((void *)0)
#endif

/* Little-endian reads that are safe on unaligned addresses and on ARMv2
 * (no halfword loads): always assemble from bytes. */
static inline u32 rd16(const u8 *p) { return p[0] | (p[1] << 8); }
static inline s32 rd16s(const u8 *p) { return (s16)(p[0] | (p[1] << 8)); }
static inline u32 rd32(const u8 *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24); }
static inline void wr16(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; }

#endif
