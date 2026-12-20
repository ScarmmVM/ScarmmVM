/* Display timing test for VGA monitors and LCDs (A3020 and other VIDC1 machines).
 *
 * RISC OS shows mode 13 (320x256) on a VGA monitor inside a 350-line, 70 Hz frame; LCDs read
 * that as 640x350 and scale it badly. This tries 320-pixel-wide timings in a standard
 * 525-line (480 visible) frame, which monitors treat as 640x480.
 *
 * Keys 1-6 pick a timing; Escape or Q quits. Each shows the same 320x200 test picture:
 * a frame round the edge, a grid every 40 pixels, a circle that is round when 320x200 fills a
 * 4:3 screen, and the timing's number in the top-left corner.
 *
 *   1  mode 13 as RISC OS sets it (what the game uses now)
 *   2  320x480 frame, picture lines doubled (400 lines, black bands top and bottom)
 *   3  320x480 frame, picture stretched to all 480 lines
 *   4  as 2, but set up from mode 28 (mode 28's sync settings)
 *   5  as 2, with mode 13's control-register sync bits
 *   6  mode 28 (640x480), picture drawn at 2x2 (reference; slow for the game)
 *   7  as 3, set up from mode 27 (same frame) as the game does, pointer at top left;
 *      M moves the pointer to mode 27 pixel (160, 240), which shows at (232, 240)
 */
#include "swi.h"

typedef unsigned char u8;
typedef unsigned int u32;

static u8 pic[320 * 200];

/* ------------------------------------------------------------------ VIDC */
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

/* Mode 13's horizontal timing on a VGA monitor (12 MHz, 400 clocks a line, 320 shown), as
   logged from RISC OS 3.10, with mode 28's 525-line frame. */
#define H_REGS 0x8031C000u, 0x8405C000u, 0x8808C000u, 0x8C084000u, 0x90304000u, 0x9430C000u, 0x9C190000u
#define V_TOTAL 0xA0830000u, 0xA4004000u, 0xA8084000u, 0xB4804000u    /* 525 lines, border 34..514 */
#define V_400   0xAC124000u, 0xB0764000u                           /* display lines 74..474 */
#define V_480   0xAC084000u, 0xB0804000u                           /* display lines 34..514 */
#define BORDER_BLACK 0x40000000u

static const u32 t_double[] = { H_REGS, V_TOTAL, V_400, BORDER_BLACK, 0xE000182Du };
static const u32 t_stretch[] = { H_REGS, V_TOTAL, V_480, BORDER_BLACK, 0xE000182Du };
static const u32 t_double_cr13[] = { H_REGS, V_TOTAL, V_400, BORDER_BLACK, 0xE000102Du };

/* ------------------------------------------------------------------ helpers */
static void set_mode(int m) {
    u8 seq[2] = { 22, (u8)m };
    os_writen(seq, 2);
    os_byte(106, 0, 0);                  /* pointer off */
    {   static const u8 cursor_off[] = { 23, 1, 0, 0, 0, 0, 0, 0, 0, 0 }; os_writen(cursor_off, sizeof cursor_off); }
}

static u8 *screen_base(void) {
    static int vars[2] = { 148, -1 };
    static int out[1];
    int r[6] = { (int)vars, (int)out };
    swix(OS_ReadVduVariables, r);
    return (u8 *)out[0];
}

/* 0 black, 1 white, 2 red, 3 green, 4 blue, 5 yellow, 6 grey */
static const u8 rgb[7][3] = { {0,0,0}, {255,255,255}, {255,0,0}, {0,255,0}, {0,0,255}, {255,255,0}, {96,96,96} };
static u8 cbyte[7];

/* In 256-colour modes the pixel byte's top bits give each gun's high bits:
   bit 4 = red bit 3, bits 5,6 = green bits 2,3, bit 7 = blue bit 3. */
static void init_colours(void) {
    int i;
    for (i = 0; i < 7; i++) {
        int r = rgb[i][0] >> 4, g = rgb[i][1] >> 4, b = rgb[i][2] >> 4;
        cbyte[i] = (u8)(i | ((r & 8) << 1) | ((g & 4) << 3) | ((g & 8) << 3) | ((b & 8) << 4));
    }
}

static void palette(void) {
    int i;
    for (i = 0; i < 7; i++) {
        u8 seq[6] = { 19, (u8)i, 16, rgb[i][0], rgb[i][1], rgb[i][2] };
        os_writen(seq, 6);
    }
}

static void wait_vsync(void) { os_byte(19, 0, 0); }

static void fill(u8 *p, int c, int n) { while (n-- > 0) *p++ = (u8)c; }
static void copy(u8 *d, const u8 *s, int n) { while (n-- > 0) *d++ = *s++; }

/* ------------------------------------------------------------------ test picture */
static void plot(int x, int y, int c) { if (x >= 0 && x < 320 && y >= 0 && y < 200) pic[y * 320 + x] = cbyte[c]; }

static const u8 digits[10][5] = {        /* 3x5 font, one row per byte, bit 2 = left */
    {7,5,5,5,7}, {2,6,2,2,7}, {7,1,7,4,7}, {7,1,7,1,7}, {5,5,7,1,1},
    {7,4,7,1,7}, {7,4,7,5,7}, {7,1,1,1,1}, {7,5,7,5,7}, {7,5,7,1,7} };

static void make_picture(int num) {
    int x, y, i;
    fill(pic, cbyte[6], sizeof pic);                                   /* grey background */
    for (y = 0; y < 200; y += 40) for (x = 0; x < 320; x++) plot(x, y, 4);   /* grid */
    for (x = 0; x < 320; x += 40) for (y = 0; y < 200; y++) plot(x, y, 4);
    for (x = 0; x < 320; x++) { plot(x, 0, 1); plot(x, 199, 1); }             /* white frame */
    for (y = 0; y < 200; y++) { plot(0, y, 1); plot(319, y, 1); }
    for (i = 0; i < 8; i++) { plot(i, i, 2); plot(319 - i, i, 2); plot(i, 199 - i, 2); plot(319 - i, 199 - i, 2); }
    /* circle: radius 80 across; 80 * 200/240 = 66.7 down, round when 200 lines fill 3/4 of the width */
    {
        int a = 80 * 256, b = 0;                                /* (a,b) rotates by ~1/64 rad */
        for (i = 0; i < 403; i++) {
            plot(160 + a / 256, 100 + (b / 256) * 200 / 240, 5);
            plot(160 + a / 256, 100 + (b / 256) * 200 / 240 + 1, 5);
            a -= b / 64; b += a / 64;
        }
    }
    {   /* the timing number, 4x scale, top left */
        const u8 *g = digits[num % 10];
        int r, c, sx, sy;
        for (r = 0; r < 5; r++) for (c = 0; c < 3; c++) if (g[r] & (4 >> c))
            for (sy = 0; sy < 6; sy++) for (sx = 0; sx < 6; sx++) plot(12 + c * 6 + sx, 12 + r * 6 + sy, 3);
    }
}

/* ------------------------------------------------------------------ the tests */
static void show(int num) {
    u8 *s;
    int y;
    make_picture(num);
    switch (num) {
    case 1:                              /* mode 13, picture 28 lines down */
        set_mode(13); palette(); s = screen_base();
        fill(s, 0, 320 * 256);
        copy(s + 28 * 320, pic, 320 * 200);
        break;
    case 2: case 4: case 5:              /* 320 x 400 lines doubled */
        set_mode(num == 4 ? 28 : 15); palette(); s = screen_base();
        for (y = 0; y < 200; y++) { copy(s + y * 640, pic + y * 320, 320); copy(s + y * 640 + 320, pic + y * 320, 320); }
        wait_vsync();
        if (num == 5) vidc_write(t_double_cr13, sizeof t_double_cr13 / 4);
        else vidc_write(t_double, sizeof t_double / 4);
        break;
    case 3: {                            /* 320 x 480: lines repeated 2,3,2,3,2 (12 per 5) */
        static const u8 rep[5] = { 2, 3, 2, 3, 2 };
        int out = 0, k;
        set_mode(15); palette(); s = screen_base();
        for (y = 0; y < 200; y++) for (k = 0; k < rep[y % 5]; k++) copy(s + 320 * out++, pic + y * 320, 320);
        wait_vsync();
        vidc_write(t_stretch, sizeof t_stretch / 4);
        break;
    }
    case 7: {
        static const u32 t[] = { H_REGS, 0xE000182Du };
        static const u8 rep[5] = { 2, 3, 2, 3, 2 };
        int out = 0, k;
        set_mode(27); palette(); s = screen_base();
        for (y = 0; y < 200; y++) for (k = 0; k < rep[y % 5]; k++) copy(s + 320 * out++, pic + y * 320, 320);
        wait_vsync();
        vidc_write(t, sizeof t / 4);
        {   /* OS_Word 21,3: pointer to (0, top) */
            static const u8 pos[5] = { 3, 0, 0, 959 & 255, 959 >> 8 };
            int r[6] = { 21, (int)pos }; swix(0x07, r); }
        os_byte(106, 1, 0);
        break;
    }
    case 6: {                            /* mode 28 native, 2x2, picture 40 lines down */
        int x;
        set_mode(28); palette(); s = screen_base();
        fill(s, 0, 640 * 480);
        for (y = 0; y < 400; y++) {
            u8 *d = s + (40 + y) * 640;
            const u8 *p = pic + (y / 2) * 320;
            for (x = 0; x < 320; x++) { d[2 * x] = p[x]; d[2 * x + 1] = p[x]; }
        }
        break;
    }
    }
}

int main(void) {
    int c, cur = 1;
    os_byte(229, 1, 0);                  /* Escape is a key */
    init_colours();
    show(cur);
    for (;;) {
        c = os_readc();
        if (c == 27 || c == 'q' || c == 'Q') break;
        if (c >= '1' && c <= '7' && c - '0' != cur) show(cur = c - '0');
        else if (c == 'm') {             /* pointer to OS (320, 480): mode 27 pixel (160, 240) */
            static const u8 pos[5] = { 3, 320 & 255, 320 >> 8, 480 & 255, 480 >> 8 };
            int r[6] = { 21, (int)pos }; swix(0x07, r);
        }
    }
    os_byte(229, 0, 0);
    set_mode(12);
    os_byte(106, 1, 0);
    os_write0("Display test finished."); os_newline();
    return 0;
}
