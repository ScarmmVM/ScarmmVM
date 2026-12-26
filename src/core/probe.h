/* Probe: a snapshot of the engine state that outside tools can read each frame (the longplay
 * driver, dev/longplay). Fixed little-endian layout, no pointers, so the Mac harness can send
 * it over a pipe and Arculator's control socket can read it from emulated RAM.
 * seq is written first and seq2 last: a reader that sees seq == seq2 has a whole frame. */
#ifndef PROBE_H
#define PROBE_H
#include "types.h"

#define PROBE_VERBS 60
#define PROBE_OBJS  120
#define PROBE_INV   48

typedef struct {
    u16 id, x, y, x2, y2;       /* verb rect, screen pixels (x2/y2 exclusive) */
    u8  curmode, type, saveid, pad;
    u8  name[48];               /* converted, Latin-1-ish game charset, 0-terminated */
} ProbeVerb;                    /* 60 bytes */

typedef struct {
    u16 id;
    s16 x, y, w, h;             /* room pixels */
    s16 walk_x, walk_y;
    u8  state, owner, parent, parentstate;
    u32 cls;
    u8  name[32];
} ProbeObj;                     /* 56 bytes */

typedef struct {
    s16 x, y, elevation, facing;
    u16 costume;
    u8  room, visible, moving, talkColor;
    u8  name[20];
} ProbeActor;                   /* 34 bytes -> padded to 36 */

typedef struct {
    char magic[8];              /* "SCMMPRB1" */
    u32 seq;
    u32 size;
    s16 room, camera_x, screen_top, screen_height, room_width, room_height;
    s16 mouse_x, mouse_y, buttons, userput, cursor_state, cutscene_sp;
    s16 sentence_num, talk_delay, have_msg, talk_actor, frame_lo, frame_hi;
    s16 nverbs, nobjs, ninv, under_mouse;   /* find_object() at the mouse (room area) */
    s16 vars[400];
    u8  msg[256];               /* the current or last message, converted */
    u8  sentence_line[80];      /* verb 100 (the sentence line), converted */
    ProbeActor actors[13];
    ProbeVerb verbs[PROBE_VERBS];
    ProbeObj objs[PROBE_OBJS];
    u16 inv[PROBE_INV];         /* objects owned by the ego */
    u32 seq2;
} Probe;

extern Probe probe;
extern int probe_on;
void probe_update(void);
#endif
