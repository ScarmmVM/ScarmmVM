/* ScarmmVM platform interface: implemented once for the Mac (SDL) and once for RISC OS. */
#ifndef PLAT_H
#define PLAT_H

#include "types.h"

/* ------------------------------------------------------------------ files
 * Names use '/' separators relative to the data directory ("Rooms/r033").
 * The RISC OS backend maps '/' to '.'. */
int  plat_file_size(const char *name);                          /* -1 if missing */
int  plat_read(const char *name, int offset, void *buf, int len);/* bytes read or -1 */
int  plat_write(const char *name, const void *buf, int len);    /* whole file; creates dirs; 1 = ok */

/* ------------------------------------------------------------------ memory */
void *plat_alloc(int size);       /* zeroed; returns 0 on failure */
void  plat_free(void *p);

/* ------------------------------------------------------------------ time */
u32  plat_millis(void);
void plat_sleep_until(u32 millis);

/* ------------------------------------------------------------------ input */
#define BTN_SELECT 1
#define BTN_ADJUST 2              /* right button */
#define BTN_MENU   4

typedef struct {
    int mouse_x, mouse_y;         /* game coordinates, 0..319 x 0..199 */
    int buttons;                  /* BTN_* currently down */
    int key;                      /* ASCII-ish key pressed this poll, 0 if none */
    int quit;
} PlatInput;

void plat_poll(PlatInput *in);

/* ------------------------------------------------------------------ video
 * fb: 320x200 VIDC pixel bytes (mode 13 format); regs: 16 x (r,g,b) bytes. */
void plat_present(const u8 *fb, const u8 *regs);
void plat_frame_start(void);          /* engine work for a frame begins (for timing) */

/* ------------------------------------------------------------------ audio
 * The front end calls tfmx_mix() (or its own renderer) from its audio callback; the core
 * brackets player changes with lock/unlock. */
void plat_audio_start(void);
void plat_audio_lock(void);
void plat_audio_unlock(void);

/* ------------------------------------------------------------------ debug */
void plat_log(const char *s);
void plat_fatal(const char *s);

#endif
