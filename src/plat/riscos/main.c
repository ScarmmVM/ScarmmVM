/* ScarmmVM RISC OS front end (A3020, RISC OS 3.10).
 *   scarmmvm <datadir> [code]   e.g. HostFS:$.!Monkey.Data 2222 (code: start-up jump, see the importer README)
 *
 * Screen: where RISC OS offers mode 27 (VGA and multisync monitors), a 320 x 480, 256-colour,
 * 60 Hz screen, which LCDs show as 640 x 480: mode 27's 525-line frame with the video chip's
 * line changed to mode 13's (12 MHz, 320 pixels, 8 bits a pixel; see select_screen). The 200
 * game lines are spread over ScarmmVM$Display lines of it:
 *   unset or 4:3  480 lines, fills a 4:3 screen
 *   5:4           440 lines, right shape on 1280 x 1024 panels (measured)
 *   Letterbox     400 lines (every line doubled)
 *   13            mode 13 as before (also used on TV and other monitors)
 */
#include "swi.h"
#include "../../core/scumm.h"
#include "../../core/watch.h"

#define OS_Find               0x0D
#define OS_GBPB               0x0C
#define OS_Mouse              0x1C
#define OS_ReadMonotonicTime  0x42

static char datadir[200];
static u8 *screen;

/* Screen layout: game line y goes to screen rows row_start[y] .. + row_count[y] - 1. */
static int vga;                       /* 1 in the 320 x 480 VGA mode, 0 in mode 13 */
static int screen_rows = 256;         /* rows in the screen mode */
static int game_top = 28, game_lines = 200;
static u16 row_start[200];
static u8 row_count[200];
static u8 prev_fb[320 * 200] __attribute__((aligned(4)));         /* what is on screen, to copy only changed lines */
static int force_full = 1;
static u8 *read_screen_base(void);
int line_same(const void *a, const void *b);   /* src/rt/mem.s: 320 word-aligned bytes equal? */
static char stat_text[2][48];         /* stats lines, drawn by stat_render in the VGA screen */
#define STAT_ROWS 24
#define STAT_W 160
static u8 stat_img[STAT_ROWS * STAT_W];      /* rendered stats, pasted over rows as they are copied */
static int stat_dirty;
#define VGA_POINTER_DX 72             /* RISC OS pointer x (mode 27 pixels) + this = our pixel */

/* ------------------------------------------------------------------ files */
static void path_for(char *out, const char *name) {
    char *d = out;
    const char *s = datadir;
    while (*s) *d++ = *s++;
    *d++ = '.';
    for (s = name; *s; s++) *d++ = (*s == '/') ? '.' : *s;
    *d = 0;
}

int plat_file_size(const char *name) {
    char path[256];
    int r[6] = { 17 };
    path_for(path, name);
    r[1] = (int)path;
    if (swix(OS_File, r) || r[0] != 1) return -1;
    return r[4];
}

int plat_read(const char *name, int offset, void *buf, int len) {
    char path[256];
    int r[6] = { 0x4F }, h;               /* open for reading, error if missing */
    path_for(path, name);
    r[1] = (int)path;
    if (swix(OS_Find, r) || !r[0]) return -1;
    h = r[0];
    r[0] = 3; r[1] = h; r[2] = (int)buf; r[3] = len; r[4] = offset;
    swix(OS_GBPB, r);
    len -= r[3];                          /* r3 = bytes not transferred */
    r[0] = 0; r[1] = h;
    swix(OS_Find, r);
    return len;
}

/* Save a whole file (filetype Data), creating parent directories. */
int plat_write(const char *name, const void *buf, int len) {
    char path[256], *p;
    int r[6];
    path_for(path, name);
    for (p = path + strlen(datadir) + 1; *p; p++) {
        if (*p == '.') {
            *p = 0;
            r[0] = 8; r[1] = (int)path; r[2] = 0; r[3] = 0; r[4] = 0; r[5] = 0;
            swix(OS_File, r);                           /* create directory (ok if it exists) */
            *p = '.';
        }
    }
    r[0] = 10; r[1] = (int)path; r[2] = 0xFFD; r[3] = 0; r[4] = (int)buf; r[5] = (int)buf + len;
    return swix(OS_File, r) == 0;
}

/* ------------------------------------------------------------------ memory: first-fit free list */
typedef struct Block { u32 size; struct Block *next; } Block;   /* size includes the header */
static Block *free_list;
extern char __bss_end[];

static void heap_init(u32 limit) {
    u32 start = ((u32)__bss_end + 15) & ~15u;
    u32 end = (limit - 96 * 1024) & ~15u;   /* leave room for the stack */
    free_list = (Block *)start;
    free_list->size = end - start;
    free_list->next = 0;
}

void *plat_alloc(int size) {
    Block **pp, *b;
    u32 need = ((u32)size + sizeof(Block) + 15) & ~15u;
    for (pp = &free_list; (b = *pp); pp = &b->next) {
        if (b->size >= need) {
            if (b->size - need >= 64) {     /* split */
                Block *rest = (Block *)((u8 *)b + need);
                rest->size = b->size - need;
                rest->next = b->next;
                *pp = rest;
                b->size = need;
            } else {
                *pp = b->next;
            }
            memset(b + 1, 0, b->size - sizeof(Block));
            return b + 1;
        }
    }
    return 0;
}

void plat_free(void *p) {
    Block *b, **pp, *n;
    if (!p) return;
    b = (Block *)p - 1;
    /* insert in address order and coalesce */
    for (pp = &free_list; (n = *pp) && n < b; pp = &n->next) {}
    b->next = n;
    *pp = b;
    if (n && (u8 *)b + b->size == (u8 *)n) { b->size += n->size; b->next = n->next; }
    if (pp != &free_list) {
        Block *prev = (Block *)((u8 *)pp - (u32)&((Block *)0)->next);
        if ((u8 *)prev + prev->size == (u8 *)b) { prev->size += b->size; prev->next = b->next; }
    }
}

/* ------------------------------------------------------------------ time */
u32 plat_millis(void) {
    int r[6] = { 0 };
    swix(OS_ReadMonotonicTime, r);
    return (u32)r[0] * 10;
}

void plat_sleep_until(u32 ms) {
    while ((s32)(ms - plat_millis()) > 0) {}
}

/* ------------------------------------------------------------------ stats display */
static int old_fx225 = 1, old_fx221 = 1;    /* key settings to restore on exit */
static int show_stats;                      /* F10, or *Set ScarmmVM$Stats 1 to start with it on */
static int border_black;                    /* pixel byte that is black in the current palette */

static void toggle_stats(void) {
    show_stats = !show_stats;
    stat_dirty = 1;
    if (!show_stats && screen) {            /* clear the two text rows */
        memset(screen, border_black, 320 * 16);
        force_full = 1;
    }
}

/* Read a system variable as a string; returns its length, or -1 if it is not set. */
static int sysvar_read(const char *name, char *buf, int size) {
    int r[6] = { (int)name, (int)buf, size - 1, 0, 0 };
    if (swix(0x23, r)) return -1;           /* OS_ReadVarVal: error if not set */
    buf[r[2]] = 0;
    return r[2];
}

static int sysvar_set(const char *name) {
    char buf[8];
    return sysvar_read(name, buf, sizeof buf) > 0;
}

/* ------------------------------------------------------------------ input */
void plat_poll(PlatInput *in) {
    int r[6] = { 0 };
    memset(in, 0, sizeof *in);
    swix(OS_Mouse, r);
    if (scumm_trace_input && r[2]) {
        static int last;
        if (r[2] != last) { char b[64]; fmt(b, sizeof b, "OS_Mouse %d,%d buttons %d", r[0], r[1], r[2]); plat_log(b); }
        last = r[2];
    }
    /* 4 OS units a pixel across; down, 4 a line in mode 13 and 2 in the VGA mode; origin bottom left */
    in->mouse_x = r[0] / 4;
    if (vga) {      /* mode 27 units: 2 a pixel; the pointer shows VGA_POINTER_DX pixels right */
        /* The mouse x can be negative here (left of the box's origin), and RISC OS 3.10 then
           returns y = 0 for clicks read from the mouse buffer, so take the position from
           OS_Word 21,4 (the current mouse position, signed 16-bit) and only the buttons
           from OS_Mouse. */
        u8 blk[5] = { 4 };
        int q[6] = { 21, (int)blk }, mx, my;
        swix(0x07, q);
        mx = (s16)(blk[1] | blk[2] << 8);
        my = (s16)(blk[3] | blk[4] << 8);
        in->mouse_x = (mx + 2 * VGA_POINTER_DX) / 2;
        in->mouse_y = ((959 - my) / 2 - game_top) * 200 / game_lines;
    } else in->mouse_y = (1023 - r[1]) / 4 - 28;
    if (in->mouse_x < 0) in->mouse_x = 0;
    if (in->mouse_x > 319) in->mouse_x = 319;
    if (in->mouse_y < 0) in->mouse_y = 0;
    if (in->mouse_y > 199) in->mouse_y = 199;
    if (r[2] & 4) in->buttons |= BTN_SELECT;
    if (r[2] & 2) in->buttons |= BTN_MENU;
    if (r[2] & 1) in->buttons |= BTN_ADJUST;
    r[0] = 129; r[1] = 0; r[2] = 0;          /* INKEY(0) */
    swix(OS_Byte, r);
    if (r[2] == 0) {
        if (r[1] == 17) in->quit = 1;            /* Ctrl-Q quits back to RISC OS */
        else if (r[1] == 0xCA) toggle_stats();   /* F10 shows/hides the performance numbers */
        else if (r[1] >= 0x81 && r[1] <= 0x89) in->key = 314 + (r[1] - 0x80);   /* F1-F9 (ScummVM codes) */
        else in->key = r[1];
    }
}

/* ------------------------------------------------------------------ video */
static u8 cur_regs[48];
static int regs_valid;
static u32 fps_t0, fps_frames, fps_busy, frame_start;

/* Frame rate and average engine time per frame, printed in the top border. */
static void show_fps(void) {
    u32 now = plat_millis();
    fps_frames++;
    if (!show_stats) {                      /* keep the counters fresh for when it is turned on */
        if (now - fps_t0 >= 2000) {
            int i;
            for (i = 0; i < PROF_N; i++) prof_ms[i] = 0;
            fps_t0 = now; fps_frames = 0; fps_busy = 0;
        }
        return;
    }
    if (now - fps_t0 >= 2000) {
        char buf[48];
        static const u8 home[] = { 31, 0, 0 };
        static const u8 row2[] = { 31, 0, 1 };
        int i;
        char *p;
        fmt(buf, sizeof buf, "%d.%d fps  %d ms/frame   ", (int)(fps_frames * 10000 / (now - fps_t0)) / 10,
            (int)(fps_frames * 10000 / (now - fps_t0)) % 10, (int)(fps_busy / fps_frames));
        if (vga) { memcpy(stat_text[0], buf, sizeof stat_text[0]); stat_dirty = 1; }
        else { os_writen(home, 3); os_write0(buf); }
        /* per-phase averages: in scr walk room act txt pres */
        p = buf;
        for (i = 0; i < PROF_N; i++) {
            p += fmt(p, 8, "%d ", (int)(prof_ms[i] / fps_frames));
            prof_ms[i] = 0;
        }
        if (!vga) { os_writen(row2, 3); os_write0(buf); }
        {   /* sound buffer fills per second (expected 1e6 / (208 * 64) = 75.1) */
            extern volatile int snd_dbg_calls;
            static int last_calls;
            char b2[24];
            int c = snd_dbg_calls;
            fmt(b2, sizeof b2, " snd %d/s  ", (int)((c - last_calls) * 1000 / (now - fps_t0)));
            last_calls = c;
            if (vga) {
                int n = strlen(buf);
                memcpy(stat_text[1], buf, n);
                memcpy(stat_text[1] + n, b2, strlen(b2) + 1 < sizeof stat_text[1] - n ? strlen(b2) + 1 : sizeof stat_text[1] - n);
                stat_text[1][sizeof stat_text[1] - 1] = 0;
            } else os_write0(b2);
        }
        fps_t0 = now; fps_frames = 0; fps_busy = 0;
    }
}

/* The stats in the VGA screen, where RISC OS text would come out wrong (it thinks the screen
   is 16 colours): digits and '.', 3 x 5 pixels each, drawn 2 rows high over the top left. */
/* Render stat_text into stat_img and put it on screen. */
static void stat_render(void) {
    static const u8 font[11][5] = {
        {7,5,5,5,7}, {2,6,2,2,7}, {7,1,7,4,7}, {7,1,7,1,7}, {5,5,7,1,1},
        {7,4,7,1,7}, {7,4,7,5,7}, {7,1,1,1,1}, {7,5,7,5,7}, {7,5,7,1,7}, {0,0,0,0,2} };
    int line, i, row, col;
    memset(stat_img, border_black, sizeof stat_img);
    for (line = 0; line < 2; line++) {
        u8 *base = stat_img + (line * 12) * STAT_W;
        for (i = 0; i < 40 && stat_text[line][i]; i++) {
            int ch = stat_text[line][i], g = ch >= '0' && ch <= '9' ? ch - '0' : ch == '.' ? 10 : -1;
            if (g < 0) continue;
            for (row = 0; row < 5; row++) for (col = 0; col < 3; col++)
                if (font[g][row] & (4 >> col)) {
                    u8 *d = base + (1 + row * 2) * STAT_W + i * 4 + col;
                    d[0] = 0xFF; d[STAT_W] = 0xFF;
                }
        }
    }
    for (row = 0; row < STAT_ROWS; row++) memcpy(screen + row * 320, stat_img + row * STAT_W, STAT_W);
    stat_dirty = 0;
}

/* ------------------------------------------------------------------ the game's cursor
 * ScummVM v5 setBuiltinCursor: MI1's cursor is a 16 x 16 crosshair (hotspot 8, 7) whose colour
 * steps through palette 15, 15, 7, 8 (white, white, light grey, dark grey), moving on every
 * second frame, and shows only while the game's cursor state is on (not in cutscenes). Here it
 * is pointer shape 2 (shape 1 stays the desktop's arrow), stretched down by the screen's line
 * scaling up to the 32 rows RISC OS allows; its colour is pointer colour 1. */
static const u16 crosshair[16] = {
    0x0080, 0x0080, 0x0080, 0x0080, 0x0080, 0x0080, 0x0000, 0x7e3f,
    0x0000, 0x0080, 0x0080, 0x0080, 0x0080, 0x0080, 0x0080, 0x0000 };
static u8 cursor_shape[4 * 64];
static int cursor_shown = -1, cursor_colour = -1, cursor_frames;

/* The watch (src/core/watch.h): SWI ArcEm chunk + 0x30, which only a patched Arculator knows
 * (it snapshots the regions in watch_desc). Anywhere else it fails: then stop calling it. */
#define SWI_ARCCTL_WATCH 0x56af0
static void watch_swi(const WatchDesc *d) {
    int r[6] = { (int)d };
    if (swix(SWI_ARCCTL_WATCH, r)) watch_hook = 0;
}

static void define_cursor(void) {
    int rows = vga ? game_lines * 16 / 200 : 16, y, j;
    if (rows > 32) rows = 32;                         /* RISC OS 3.10's limit for a pointer shape */
    u8 blk[10];
    memset(cursor_shape, 0, sizeof cursor_shape);
    for (y = 0; y < rows; y++) {
        u16 bits = crosshair[y * 16 / rows];
        for (j = 0; j < 16; j++)                      /* bit j is column 15 - j */
            if (bits & (1 << j)) {
                int x = 15 - j;
                cursor_shape[y * 4 + x / 4] |= 1 << (2 * (x & 3));      /* colour 1 */
            }
    }
    blk[0] = 0; blk[1] = 2; blk[2] = 4; blk[3] = (u8)rows;   /* OS_Word 21,0: define pointer shape 2 */
    blk[4] = 8; blk[5] = (u8)(7 * rows / 16);
    blk[6] = (u8)(int)cursor_shape; blk[7] = (u8)((int)cursor_shape >> 8);
    blk[8] = (u8)((int)cursor_shape >> 16); blk[9] = (u8)((int)cursor_shape >> 24);
    { int q[6] = { 21, (int)blk }; swix(0x07, q); }
    cursor_shown = -1; cursor_colour = -1;
}

static void update_cursor(void) {
    static const u8 grey[4] = { 255, 255, 170, 85 };   /* EGA 15, 15, 7, 8 */
    int show = g.cursor_state > 0, c;
    if (show != cursor_shown) {
        os_byte(106, show ? 2 : 0, 0);
        cursor_shown = show;
    }
    c = grey[(cursor_frames++ >> 1) & 3];
    if (c != cursor_colour) {
        u8 seq[6] = { 19, 1, 25, (u8)c, (u8)c, (u8)c };
        os_writen(seq, 6);
        cursor_colour = c;
    }
}

void plat_present(const u8 *fb, const u8 *regs) {
    int i;
    unsigned *d;
    const unsigned *s;
    update_cursor();
    if (!regs_valid || memcmp(regs, cur_regs, 48)) {
        for (i = 0; i < 16; i++) {
            u8 seq[6] = { 19, (u8)i, 16, regs[i * 3], regs[i * 3 + 1], regs[i * 3 + 2] };
            os_writen(seq, 6);
        }
        memcpy(cur_regs, regs, 48);
        regs_valid = 1;
        /* The 28 lines above and below the game are pixel byte 0, whose colour depends on the
           room's register 0 (red in some daylight rooms). Fill them with this palette's black:
           the register whose guns are all 0 (SCUMM colour 0 is always fitted exactly). */
        for (i = 0; i < 16; i++)
            if (!regs[i * 3] && !regs[i * 3 + 1] && !regs[i * 3 + 2]) break;
        if (i < 16) {
            int bottom = game_top + game_lines;
            border_black = i;
            memset(screen, i, game_top * 320);
            memset(screen + bottom * 320, i, (screen_rows - bottom) * 320);
        }
        force_full = 1;
    }
    (void)d; (void)s;
    if (!vga) memcpy(screen + 28 * 320, fb, 320 * 200);          /* LDM/STM block copy (src/rt/mem.s) */
    else {
        /* Each game line covers 2 or 3 screen rows; copy only lines that changed. */
        int y, k;
        for (y = 0; y < 200; y++) {
            const u8 *src = fb + y * 320;
            u8 *old = prev_fb + y * 320;
            if (!force_full && line_same(src, old)) continue;
            memcpy(old, src, 320);
            for (k = 0; k < row_count[y]; k++) {
                int row = row_start[y] + k;
                u8 *d = screen + row * 320;
                memcpy(d, src, 320);
                if (show_stats && row < STAT_ROWS) memcpy(d, stat_img + row * STAT_W, STAT_W);
            }
        }
        force_full = 0;
    }
    fps_busy += plat_millis() - frame_start;
    show_fps();
    if (vga && show_stats && stat_dirty) stat_render();
}

/* Called by the core when a frame's work starts (after the frame-pacing wait). */
void plat_frame_start(void) { frame_start = plat_millis(); }

void plat_audio_stop(void);             /* sound.c */

/* ------------------------------------------------------------------ debug */
static char logbuf[16384];
static int loglen;

void plat_log(const char *s) {
    if (loglen + (int)strlen(s) + 2 > (int)sizeof logbuf) {     /* full: keep the newer half */
        int half = sizeof logbuf / 2;
        memmove(logbuf, logbuf + loglen - half, half);
        loglen = half;
    }
    while (*s && loglen < (int)sizeof logbuf - 2) logbuf[loglen++] = *s++;
    if (loglen < (int)sizeof logbuf - 1) logbuf[loglen++] = '\n';
    logbuf[loglen] = 0;
}

/* ------------------------------------------------------------------ screen mode */
#define OS_CheckModeValid  0x3F

/* Write words to VIDC (0x3400000), which only answers in supervisor mode. */
static void vidc_write(const u32 *vals, int n) {
    register const u32 *p __asm__("r0") = vals;
    register int c __asm__("r1") = n;
    __asm__ volatile(
        "swi   0x16\n\t"                 /* OS_EnterOS */
        "mov   r3, #0x03400000\n"
        "1:\n\t"
        "ldr   r2, [r0], #4\n\t"
        "str   r2, [r3]\n\t"
        "subs  r1, r1, #1\n\t"
        "bne   1b\n\t"
        "teqp  pc, #0\n\t"               /* back to user mode */
        "mov   r0, r0\n\t"
        : "+r"(p), "+r"(c) : : "r2", "r3", "memory", "cc");
}

/* Mode 13's line on a VGA monitor, as RISC OS 3.10 programs it: 12 MHz, 400 clocks a line,
   320 pixels shown; then the control register: 12 MHz, 8 bits a pixel, mode 27's sync bits.
   Mode 27 already has the frame we want (525 lines, 480 shown from line 34) and exactly
   320 x 480 bytes of screen memory. Tested on an A3020 with an LCD (shown as 640 x 480). */
static const u32 vga_line[] = {
    0x8031C000, 0x8405C000, 0x8808C000, 0x8C084000, 0x90304000, 0x9430C000, 0x9C190000,
    0xE000182D };

/* OS_Word 21,1: mouse bounding box in OS units (left, bottom, right, top). */
static void mouse_box(int l, int b, int r, int t) {
    u8 blk[9];
    int q[6];
    blk[0] = 1;
    blk[1] = (u8)l; blk[2] = (u8)(l >> 8); blk[3] = (u8)b; blk[4] = (u8)(b >> 8);
    blk[5] = (u8)r; blk[6] = (u8)(r >> 8); blk[7] = (u8)t; blk[8] = (u8)(t >> 8);
    q[0] = 21; q[1] = (int)blk;
    swix(0x07, q);
}

/* Choose the screen mode and lay out the game lines in it. */
static void select_screen(void) {
    char buf[16];
    int lines = 480, y, r[6];
    if (sysvar_read("ScarmmVM$Display", buf, sizeof buf) > 0) {
        if (buf[0] == '1' && buf[1] == '3' && !buf[2]) lines = 0;
        else if (buf[0] == '5' && buf[1] == ':' && buf[2] == '4' && !buf[3]) lines = 440;   /* measured on a 1280 x 1024 panel */
        else if (buf[0] == 'L' || buf[0] == 'l') lines = 400;
    }
    r[0] = 27;
    if (lines && !swix(OS_CheckModeValid, r) && r[0] == 27) {     /* VGA or multisync monitor */
        static const u8 m[] = { 22, 27 };
        os_writen(m, 2);
        vga = (os_byte(135, 0, 0) >> 8) == 27;
    }
    if (vga) {
        int bottom;
        screen_rows = 480;
        game_lines = lines;
        game_top = (480 - lines) / 2;
        for (y = 0; y < 200; y++) {
            row_start[y] = (u16)(game_top + y * lines / 200);
            row_count[y] = (u8)((y + 1) * lines / 200 - y * lines / 200);
        }
        memset(read_screen_base(), 0, 320 * 480);
        os_byte(19, 0, 0);                                 /* change line timing in the flyback */
        vidc_write(vga_line, sizeof vga_line / 4);
        /* keep the pointer over the game picture: x so that pointer + 72 is 0..319 */
        bottom = game_top + lines - 1;
        mouse_box(-2 * VGA_POINTER_DX, (479 - bottom) * 2, (319 - VGA_POINTER_DX) * 2 + 1, (479 - game_top) * 2 + 1);
    } else {
        static const u8 m[] = { 22, 13 };
        os_writen(m, 2);
    }
    { static const u8 c[] = { 23, 1, 0, 0, 0, 0, 0, 0, 0, 0 }; os_writen(c, sizeof c); }   /* no text cursor */
}

static void restore_screen(void) {
    static const u8 m[] = { 22, 12, 20 };
    plat_audio_stop();                     /* put the system sound handler back first */
    os_byte(225, old_fx225, 0);            /* function keys back as they were (normally *Key strings) */
    os_byte(221, old_fx221, 0);
    os_byte(229, 0, 0);
    os_writen(m, sizeof m);
    os_byte(106, 1, 0);                    /* the desktop's arrow pointer again */
}

void plat_fatal(const char *s) {
    char *p;
    restore_screen();
    for (p = logbuf; *p; p++) { if (*p == '\n') os_newline(); else os_writec(*p); }
    os_write0("FATAL: "); os_write0(s); os_newline();
    {
        int r[6] = { 0, 0x58454241, 1 };
        swix(0x11, r);                    /* OS_Exit */
    }
}

static u8 *read_screen_base(void) {
    static int vars[2] = { 148, -1 };
    static int out[1];
    int r[6] = { (int)vars, (int)out };
    swix(OS_ReadVduVariables, r);
    return (u8 *)out[0];
}

int main(void) {
    int r[6] = { 0 };
    const char *tail;
    char *d = datadir;
    swix(OS_GetEnv, r);
    heap_init(r[1]);
    tail = (const char *)r[0];
    while (*tail > ' ') tail++;
    while (*tail == ' ') tail++;
    if (*tail < ' ') { os_write0("usage: scarmmvm <datadir>"); os_newline(); return 1; }
    while (*tail > ' ' && d < datadir + sizeof datadir - 1) *d++ = *tail++;
    *d = 0;
    while (*tail == ' ') tail++;                /* optional start-up jump code, e.g. 2222 */
    {
        int neg = *tail == '-', v = 0;
        if (neg) tail++;
        while (*tail >= '0' && *tail <= '9') v = v * 10 + (*tail++ - '0');
        scumm_boot_param = neg ? -v : v;
    }

    os_byte(229, 1, 0);                   /* Escape is a key, not an event */
    old_fx225 = os_byte(225, 0x80, 0) & 0xFF;   /* F1-F9 return &81-&89 instead of *Key strings */
    old_fx221 = os_byte(221, 0xC0, 0) & 0xFF;   /* F10-F12 return &CA-&CC */
    select_screen();
    screen = read_screen_base();
    show_stats = sysvar_set("ScarmmVM$Stats");
    scumm_trace_input = sysvar_set("ScarmmVM$Dump");    /* with the dump: log clicks and walks too */
    {   /* dev/longplay drives the game from outside the emulator: the probe block (costs the
           A3020 time each frame) or the watch (a patched Arculator takes the state itself) */
        extern int probe_on;
        probe_on = sysvar_set("ScarmmVM$Probe");
        if (sysvar_set("ScarmmVM$Watch")) watch_hook = watch_swi;
    }
    memset(screen, 0, 320 * screen_rows);
    define_cursor();                      /* the game's crosshair, shown when the game wants it */

    scumm_main();

    if (sysvar_set("ScarmmVM$Dump")) {       /* debugging: engine state to <datadir>.Dump on exit */
        scumm_dump_state();
        plat_write("Dump", logbuf, loglen);
    }
    restore_screen();
    {
        char *p;
        for (p = logbuf; *p; p++) { if (*p == '\n') os_newline(); else os_writec(*p); }
    }
    return 0;
}
