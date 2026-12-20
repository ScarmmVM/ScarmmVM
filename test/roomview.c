/* roomview: show converted Monkey Island room backgrounds in mode 13 (320x256, 256 colours).
 *
 *   roomview <dir>      where <dir> holds Index and Rooms.rNNN (from tools/mkrooms.py)
 *
 * Keys: Left/Right scroll wide rooms, Space/Return next room, Backspace previous, Escape quits.
 */
#include "swi.h"

typedef unsigned char u8;
typedef unsigned short u16;

#define SCREEN_W 320
#define SCREEN_H 256

static u8 roombuf[200 * 1024];
static u8 indexbuf[512];
static char path[256];
static char dir[200];

static int rd16(const u8 *p) { return p[0] | (p[1] << 8); }

static void strcpy_(char *d, const char *s) { while ((*d++ = *s++)) ; }
static char *strend(char *s) { while (*s) s++; return s; }

static void vdu(const u8 *seq, int n) { os_writen(seq, n); }

static void fatal(os_error *e) {
    u8 m[2] = { 22, 12 };
    vdu(m, 2);
    os_write0(e ? e->errmess : "error"); os_newline();
}

/* OS_File 255: load a whole file at addr. Returns error or 0. */
static os_error *load(const char *name, void *addr, int max) {
    int r[6] = { 17, (int)name };
    os_error *e = swix(OS_File, r);           /* read catalogue info: r0 = object type, r4 = length */
    if (e) return e;
    if (r[0] != 1 || r[4] > max) {
        static os_error err = { 0, "file missing or too big" };
        return &err;
    }
    r[0] = 255; r[1] = (int)name; r[2] = (int)addr; r[3] = 0;
    return swix(OS_File, r);
}

static u8 *screen_base(void) {
    static int vars[2] = { 148, -1 };          /* ScreenStart */
    static int out[1];
    int r[6] = { (int)vars, (int)out };
    swix(OS_ReadVduVariables, r);
    return (u8 *)out[0];
}

static void set_palette(const u8 *regs) {
    int i;
    for (i = 0; i < 16; i++) {
        u8 seq[6] = { 19, (u8)i, 16, regs[i * 3], regs[i * 3 + 1], regs[i * 3 + 2] };
        vdu(seq, 6);
    }
}

/* Draw the room at horizontal scroll position sx, vertically centred. */
static void draw(u8 *scr, const u8 *pix, int w, int h, int sx) {
    int top = (SCREEN_H - 200) / 2 + (h < 200 ? (200 - h) / 2 : 0);
    int y, x;
    for (y = 0; y < h && top + y < SCREEN_H; y++) {
        unsigned *d = (unsigned *)(scr + (top + y) * SCREEN_W);
        const u8 *s = pix + y * w + sx;
        /* sx is a multiple of 8 and rows are word aligned: copy words, but the room
           pixels may not be word aligned, so assemble each word from bytes. */
        for (x = 0; x < SCREEN_W / 4; x++, s += 4)
            d[x] = s[0] | (s[1] << 8) | (s[2] << 16) | (s[3] << 24);
    }
}

/* Fill the screen with pixel byte b (use the room's byte for SCUMM colour 0, black). */
static void clear(u8 *scr, u8 b) {
    unsigned *d = (unsigned *)scr, v = b * 0x01010101u;
    int i;
    for (i = 0; i < SCREEN_W * SCREEN_H / 4; i++) d[i] = v;
}

int main(void) {
    int r[6] = { 0 };
    const char *tail;
    int nrooms, cur = 0, old_mode;
    os_error *e;

    /* Command tail: OS_GetEnv r0 = full command line; skip the program name. */
    swix(OS_GetEnv, r);
    tail = (const char *)r[0];
    while (*tail > ' ') tail++;
    while (*tail == ' ') tail++;
    if (*tail < ' ') { os_write0("usage: roomview <dir>"); os_newline(); return 1; }
    { char *d = dir; while (*tail > ' ' && d < dir + sizeof dir - 1) *d++ = *tail++; *d = 0; }

    strcpy_(path, dir); strcpy_(strend(path), ".Index");
    if ((e = load(path, indexbuf, sizeof indexbuf))) { fatal(e); return 1; }
    nrooms = rd16(indexbuf);

    old_mode = os_byte(135, 0, 0) >> 8;      /* current screen mode in r2 */
    os_byte(4, 1, 0);                         /* cursor keys return codes 136-139 */
    os_byte(229, 1, 0);                       /* Escape key returns 27 instead of an escape event */
    { static const u8 m[] = { 22, 13, 23, 1, 0, 0, 0, 0, 0, 0, 0, 0 }; vdu(m, sizeof m); }

    for (;;) {
        int num = rd16(indexbuf + 2 + cur * 2), w, h, sx = 0, key;
        u8 *scr = screen_base();
        char *p;

        strcpy_(path, dir); p = strend(path);
        strcpy_(p, ".Rooms.r000");
        p[8] = '0' + num / 100; p[9] = '0' + num / 10 % 10; p[10] = '0' + num % 10;
        if ((e = load(path, roombuf, sizeof roombuf))) { fatal(e); break; }
        w = rd16(roombuf + 4); h = rd16(roombuf + 6);

        clear(scr, roombuf[12 + 48]);          /* lut[0] */
        set_palette(roombuf + 12);
        for (;;) {
            draw(scr, roombuf + 12 + 48 + 32, w, h, sx);
            key = os_readc();
            if (key == 136 && sx > 0) sx -= 8;
            else if (key == 137 && sx + SCREEN_W < w) sx += 8;
            else if (key == 32 || key == 13 || key == 8 || key == 127 || key == 27) break;
        }
        if (key == 27) break;
        if (key == 8 || key == 127) cur = (cur + nrooms - 1) % nrooms;
        else cur = (cur + 1) % nrooms;
    }

    os_byte(229, 0, 0);
    os_byte(4, 0, 0);
    { u8 m[3] = { 22, (u8)old_mode, 20 }; vdu(m, 3); }
    return 0;
}
