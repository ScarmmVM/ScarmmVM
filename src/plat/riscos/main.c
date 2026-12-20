/* ScarmVM RISC OS front end (A3020, RISC OS 3.10, mode 13).
 *   scarmvm <datadir> [code]   e.g. HostFS:$.!Monkey.Data 2222 (code: start-up jump, see the importer README)
 */
#include "swi.h"
#include "../../core/scumm.h"

#define OS_Find               0x0D
#define OS_GBPB               0x0C
#define OS_Mouse              0x1C
#define OS_ReadMonotonicTime  0x42

static char datadir[200];
static u8 *screen;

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
static int show_stats;                      /* F10, or *Set ScarmVM$Stats 1 to start with it on */
static int border_black;                    /* pixel byte that is black in the current palette */

static void toggle_stats(void) {
    show_stats = !show_stats;
    if (!show_stats && screen) memset(screen, border_black, 320 * 16);    /* clear the two text rows */
}

static int sysvar_set(const char *name) {
    char buf[8];
    int r[6] = { (int)name, (int)buf, sizeof buf, 0, 0 };
    if (swix(0x23, r)) return 0;            /* OS_ReadVarVal: error if not set */
    return r[2] > 0;
}

/* ------------------------------------------------------------------ input */
void plat_poll(PlatInput *in) {
    int r[6] = { 0 };
    memset(in, 0, sizeof *in);
    swix(OS_Mouse, r);
    /* mode 13: 4 OS units per pixel both ways, origin bottom left; game area starts 28 lines down */
    in->mouse_x = r[0] / 4;
    in->mouse_y = (1023 - r[1]) / 4 - 28;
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
        os_writen(home, 3);
        os_write0(buf);
        /* per-phase averages: in scr walk room act txt pres */
        p = buf;
        for (i = 0; i < PROF_N; i++) {
            p += fmt(p, 8, "%d ", (int)(prof_ms[i] / fps_frames));
            prof_ms[i] = 0;
        }
        os_writen(row2, 3);
        os_write0(buf);
        {   /* sound buffer fills per second (expected 1e6 / (208 * 64) = 75.1) */
            extern volatile int snd_dbg_calls;
            static int last_calls;
            char b2[24];
            int c = snd_dbg_calls;
            fmt(b2, sizeof b2, " snd %d/s  ", (int)((c - last_calls) * 1000 / (now - fps_t0)));
            last_calls = c;
            os_write0(b2);
        }
        fps_t0 = now; fps_frames = 0; fps_busy = 0;
    }
}

void plat_present(const u8 *fb, const u8 *regs) {
    int i;
    unsigned *d;
    const unsigned *s;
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
            border_black = i;
            memset(screen, i, 28 * 320);
            memset(screen + 228 * 320, i, 28 * 320);
        }
    }
    (void)d; (void)s;
    memcpy(screen + 28 * 320, fb, 320 * 200);         /* LDM/STM block copy (src/rt/mem.s) */
    fps_busy += plat_millis() - frame_start;
    show_fps();
}

/* Called by the core when a frame's work starts (after the frame-pacing wait). */
void plat_frame_start(void) { frame_start = plat_millis(); }

void plat_audio_stop(void);             /* sound.c */

/* ------------------------------------------------------------------ debug */
static char logbuf[4096];
static int loglen;

void plat_log(const char *s) {
    while (*s && loglen < (int)sizeof logbuf - 2) logbuf[loglen++] = *s++;
    if (loglen < (int)sizeof logbuf - 1) logbuf[loglen++] = '\n';
    logbuf[loglen] = 0;
}

static void restore_screen(void) {
    static const u8 m[] = { 22, 12, 20 };
    plat_audio_stop();                     /* put the system sound handler back first */
    os_byte(225, old_fx225, 0);            /* function keys back as they were (normally *Key strings) */
    os_byte(221, old_fx221, 0);
    os_byte(229, 0, 0);
    os_writen(m, sizeof m);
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
    if (*tail < ' ') { os_write0("usage: scarmvm <datadir>"); os_newline(); return 1; }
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
    { static const u8 m[] = { 22, 13, 23, 1, 0, 0, 0, 0, 0, 0, 0, 0 }; os_writen(m, sizeof m); }
    screen = read_screen_base();
    show_stats = sysvar_set("ScarmVM$Stats");
    memset(screen, 0, 320 * 256);
    os_byte(106, 1, 0);                   /* show the mouse pointer */

    scumm_main();

    restore_screen();
    {
        char *p;
        for (p = logbuf; *p; p++) { if (*p == '\n') os_newline(); else os_writec(*p); }
    }
    return 0;
}
