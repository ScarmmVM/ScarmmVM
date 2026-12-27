/* Watch: lets an emulator take the engine state from outside, at no cost to the emulated
 * machine (the longplay recordings, dev/longplay). Replaces the probe on RISC OS.
 *
 * watch_desc lists, by name, the memory regions a reader needs (parts of g, the text module's
 * message) and the layout of the structs inside them. Once a frame, at the point where the
 * probe used to be filled, watch_hook (set by the platform) is called with &watch_desc: on
 * RISC OS that is one SWI which a patched Arculator handles itself, copying every region at
 * that instant (a consistent snapshot; the ARM sees a SWI that does nothing). Strings the
 * regions point at (names in the room file, renamed objects, long verb names) are read live:
 * they don't change during a frame. */
#ifndef WATCH_H
#define WATCH_H
#include "types.h"

typedef struct { const char *name; const void *addr; u32 len; } WatchRegion;
typedef struct { const char *name; u32 value; } WatchField;   /* struct offsets and sizes */
typedef struct {
    char magic[8];                 /* "SCMMWAT1" */
    u32 nregions, nfields;
    const WatchRegion *regions;
    const WatchField *fields;
} WatchDesc;

extern WatchDesc watch_desc;
extern void (*watch_hook)(const WatchDesc *);
#endif
