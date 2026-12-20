/* Classic costume renderer (ScummVM costume.cpp / base-costume.cpp), unscaled.
 * Pixels: column-major runs; colour = byte >> 4, run = byte & 15 (0: next byte is the run). */
#include "scumm.h"
#include "box.h"

/* ScummVM smallCostumeScaleTable (costume.cpp): which rows/columns survive scaling. */
static const u8 scale_table[256] = {
    0xFF, 0xFD, 0x7D, 0xBD, 0x3D, 0xDD, 0x5D, 0x9D,
    0x1D, 0xED, 0x6D, 0xAD, 0x2D, 0xCD, 0x4D, 0x8D,
    0x0D, 0xF5, 0x75, 0xB5, 0x35, 0xD5, 0x55, 0x95,
    0x15, 0xE5, 0x65, 0xA5, 0x25, 0xC5, 0x45, 0x85,
    0x05, 0xF9, 0x79, 0xB9, 0x39, 0xD9, 0x59, 0x99,
    0x19, 0xE9, 0x69, 0xA9, 0x29, 0xC9, 0x49, 0x89,
    0x09, 0xF1, 0x71, 0xB1, 0x31, 0xD1, 0x51, 0x91,
    0x11, 0xE1, 0x61, 0xA1, 0x21, 0xC1, 0x41, 0x81,
    0x01, 0xFB, 0x7B, 0xBB, 0x3B, 0xDB, 0x5B, 0x9B,
    0x1B, 0xEB, 0x6B, 0xAB, 0x2B, 0xCB, 0x4B, 0x8B,
    0x0B, 0xF3, 0x73, 0xB3, 0x33, 0xD3, 0x53, 0x93,
    0x13, 0xE3, 0x63, 0xA3, 0x23, 0xC3, 0x43, 0x83,
    0x03, 0xF7, 0x77, 0xB7, 0x37, 0xD7, 0x57, 0x97,
    0x17, 0xE7, 0x67, 0xA7, 0x27, 0xC7, 0x47, 0x87,
    0x07, 0xEF, 0x6F, 0xAF, 0x2F, 0xCF, 0x4F, 0x8F,
    0x0F, 0xDF, 0x5F, 0x9F, 0x1F, 0xBF, 0x3F, 0x7F,
    0x00, 0x80, 0x40, 0xC0, 0x20, 0xA0, 0x60, 0xE0,
    0x10, 0x90, 0x50, 0xD0, 0x30, 0xB0, 0x70, 0xF0,
    0x08, 0x88, 0x48, 0xC8, 0x28, 0xA8, 0x68, 0xE8,
    0x18, 0x98, 0x58, 0xD8, 0x38, 0xB8, 0x78, 0xF8,
    0x04, 0x84, 0x44, 0xC4, 0x24, 0xA4, 0x64, 0xE4,
    0x14, 0x94, 0x54, 0xD4, 0x34, 0xB4, 0x74, 0xF4,
    0x0C, 0x8C, 0x4C, 0xCC, 0x2C, 0xAC, 0x6C, 0xEC,
    0x1C, 0x9C, 0x5C, 0xDC, 0x3C, 0xBC, 0x7C, 0xFC,
    0x02, 0x82, 0x42, 0xC2, 0x22, 0xA2, 0x62, 0xE2,
    0x12, 0x92, 0x52, 0xD2, 0x32, 0xB2, 0x72, 0xF2,
    0x0A, 0x8A, 0x4A, 0xCA, 0x2A, 0xAA, 0x6A, 0xEA,
    0x1A, 0x9A, 0x5A, 0xDA, 0x3A, 0xBA, 0x7A, 0xFA,
    0x06, 0x86, 0x46, 0xC6, 0x26, 0xA6, 0x66, 0xE6,
    0x16, 0x96, 0x56, 0xD6, 0x36, 0xB6, 0x76, 0xF6,
    0x0E, 0x8E, 0x4E, 0xCE, 0x2E, 0xAE, 0x6E, 0xEE,
    0x1E, 0x9E, 0x5E, 0xDE, 0x3E, 0xBE, 0x7E, 0xFE
};

/* Scaled limb (ScummVM paintCelByleRLECommon + byleRLEDecode, v4 index stepping).
 * xc/yc are the limb offsets before mirroring; positions in screen coordinates. */
static void draw_scaled(Actor *a, const u8 *src, int w, int h, int xc, int yc, int to_right,
                        const u8 *pal, int shr, int mask, const u8 *zmask, int mpitch, int left) {
    int sx = a->scalex, sy = a->scaley, i, j, step;
    int x = a->x - left, y = a->y - a->elevation;
    int xstep, sxi, syi, col = 0, row, len, color, cx, cy, yi;
    /* x start: xc is the raw limb offset (ScummVM does not mirror it on the scaled path) */
    xstep = -1;
    if (xc < 0) { xc = -xc; xstep = 1; }
    if (to_right) {
        sxi = j = (128 - xc) & 0xFF;
        for (i = 0; i < xc; i++) if (scale_table[j++ & 0xFF] < sx) x -= xstep;
    } else {
        sxi = j = (128 + xc) & 0xFF;
        for (i = 0; i < xc; i++) if (scale_table[j-- & 0xFF] < sx) x += xstep;
    }
    /* y start */
    step = -1;
    if (yc < 0) { yc = -yc; step = 1; }
    syi = j = (128 - yc) & 0xFF;
    for (i = 0; i < yc; i++) if (scale_table[j++ & 0xFF] < sy) y -= step;
    xstep = to_right ? 1 : -1;

    cx = x; cy = y; row = 0; yi = syi;
    while (col < w) {
        int b = *src++;
        color = b >> shr;
        len = b & mask;
        if (!len) len = *src++;
        while (len-- && col < w) {
            if (scale_table[yi++ & 0xFF] < sy) {
                if (color && cx >= 0 && cx < SCREEN_W && cy >= 0 && cy < g.screen_height) {
                    int rx = cx + left;
                    if (!zmask || !(zmask[cy * mpitch + (rx >> 3)] & (0x80 >> (rx & 7))))
                        g.fb[(g.screen_top + cy) * SCREEN_W + cx] = pal[color];
                }
                cy++;
            }
            if (++row >= h) {
                row = 0;
                col++;
                cy = y;
                yi = syi;
                if (scale_table[sxi & 0xFF] < sx) cx += xstep;
                sxi = (sxi + 1) & 0xFF;            /* v4: always +1 (MI1 floppy behaviour) */
            }
        }
    }
}

/* Decoded-picture cache. Costume pictures are column-major RLE with short runs (the title
 * clouds average under 3 pixels a run), and decoding them every frame cost the ARM250 about
 * 110 ms a frame on the title screen. Unscaled pictures are decoded once into row-major
 * colour indices (0 = transparent) and then copied. Costume data is never freed, so the
 * picture's address identifies it. When the pool is full it is simply emptied. */
#define PCACHE_BYTES  (96 * 1024)
#define PCACHE_SLOTS  96
static u8 *pcache;
static int pcache_used, pcache_n;
static struct { const u8 *src; u8 *bmp; } pcache_ent[PCACHE_SLOTS];

static const u8 *cached_picture(const u8 *src, int w, int h, int shr, int mask) {
    int i, size = w * h, col = 0, row = 0;
    u8 *bmp, *d;
    for (i = 0; i < pcache_n; i++)
        if (pcache_ent[i].src == src) return pcache_ent[i].bmp;
    if (size <= 0 || size > PCACHE_BYTES / 4) return 0;
    if (!pcache) pcache = plat_alloc(PCACHE_BYTES);
    if (!pcache) return 0;
    if (pcache_used + size > PCACHE_BYTES || pcache_n == PCACHE_SLOTS) pcache_used = pcache_n = 0;
    bmp = pcache + pcache_used;
    pcache_used += (size + 3) & ~3;
    pcache_ent[pcache_n].src = src;
    pcache_ent[pcache_n++].bmp = bmp;
    d = bmp;
    while (col < w) {
        int b = *src++, color = b >> shr, len = b & mask;
        if (!len) len = *src++;
        while (len-- && col < w) {
            d[row * w] = color;
            if (++row >= h) { row = 0; col++; d = bmp + col; }
        }
    }
    return bmp;
}

/* Draw a cached picture: x is the screen column of picture column 0, mirrored pictures run
 * leftwards from there (as the RLE path does). */
static void draw_cached(const u8 *bmp, int w, int h, int x, int y, int to_right, const u8 *pal,
                        const u8 *zmask, int mpitch, int left) {
    int c0 = 0, c1 = w, r0 = 0, r1 = h, r, n;
    /* clip columns: screen column of picture column c is x + c (or x - c when mirrored) */
    if (to_right) {
        if (x < 0) c0 = -x;
        if (x + w > SCREEN_W) c1 = SCREEN_W - x;
    } else {
        if (x >= SCREEN_W) c0 = x - SCREEN_W + 1;
        if (x - w + 1 < 0) c1 = x + 1;
    }
    if (y < 0) r0 = -y;
    if (y + h > g.screen_height) r1 = g.screen_height - y;
    if (c0 >= c1 || r0 >= r1) return;
    n = c1 - c0;
    for (r = r0; r < r1; r++) {
        const u8 *s = bmp + r * w + c0;
        u8 *d = g.fb + (g.screen_top + y + r) * SCREEN_W + (to_right ? x + c0 : x - c0);
        int k = n;
        if (!zmask) {
            if (to_right) { do { int c = *s++; if (c) *d = pal[c]; d++; } while (--k); }
            else          { do { int c = *s++; if (c) *d = pal[c]; d--; } while (--k); }
        } else {
            int sx = (to_right ? x + c0 : x - c0) + left, step = to_right ? 1 : -1;
            const u8 *m = zmask + (y + r) * mpitch;
            do {
                int c = *s++;
                if (c && !(m[sx >> 3] & (0x80 >> (sx & 7)))) *d = pal[c];
                d += step; sx += step;
            } while (--k);
        }
    }
}

void costume_draw(Actor *a) {
    const u8 *co = res_costume(a->costume), *cmds, *fo;
    int ncol = (co[7] & 0x7F) == 0x59 ? 32 : 16;
    int shr = ncol == 32 ? 3 : 4, mask = ncol == 32 ? 7 : 15;
    int to_right = new_dir_to_old(a->facing) != 0 || (co[7] & 0x80);
    int actor_x = a->x - (g.camera_x - SCREEN_W / 2), actor_y = a->y - a->elevation;
    int xmove = 0, ymove = 0, limb;
    u8 pal[32];
    int i, minx = 32767, maxx = -32768, miny = 32767, maxy = -32768, mpitch;
    const u8 *zmask = gfx_actor_mask(a, &mpitch);
    /* ScummVM drawActorCostume (v4): scale-slot boxes are re-evaluated at the current position */
    if (!a->ignoreBoxes && a->cur_box != INVALID_BOX && (box_raw_scale(a->cur_box) & 0x8000))
        a->scalex = a->scaley = box_get_scale(a->cur_box, a->x, a->y);
    int left = g.camera_x - SCREEN_W / 2;

    for (i = 0; i < ncol; i++) {
        int c = a->palette[i] != 0xFF ? a->palette[i] : co[8 + i];
        pal[i] = g.room_palette_map[c & 31];
    }
    cmds = co + rd16(co + 8 + ncol);
    fo = co + 8 + ncol + 2;

    for (limb = 0; limb < 16; limb++) {
        const u8 *frameptr, *src;
        int code, w, h, xc, yc, x, y, col, row, len, color;
        if (a->cost.curpos[limb] == 0xFFFF || (a->cost.stopped & (1 << limb))) continue;
        code = cmds[a->cost.curpos[limb] & 0x7FFF] & 0x7F;
        if (code == 0x7B) continue;
        frameptr = co + rd16(fo + limb * 2);
        src = co + rd16(frameptr + code * 2);
        w = rd16(src); h = rd16(src + 2);
        xc = xmove + rd16s(src + 4);
        yc = ymove + rd16s(src + 6);
        xmove += rd16s(src + 8);
        ymove -= rd16s(src + 10);
        src += 12;
        if (!to_right) xc = -xc;
        x = actor_x + xc;
        y = actor_y + yc;
        /* bounds for hit testing (room coordinates) */
        {
            int l = to_right ? x : x - w, r = to_right ? x + w : x;
            int rl = l + g.camera_x - SCREEN_W / 2, rr = r + g.camera_x - SCREEN_W / 2;
            if (rl < minx) minx = rl;
            if (rr > maxx) maxx = rr;
            if (y < miny) miny = y;
            if (y + h > maxy) maxy = y + h;
        }
        if (a->scalex != 255 || a->scaley != 255) {
            draw_scaled(a, src, w, h, to_right ? xc : -xc, yc, to_right, pal, shr, mask, zmask, mpitch, left);
            continue;
        }
        {
#ifndef SCARM_NO_PCACHE
            const u8 *bmp = cached_picture(src, w, h, shr, mask);
            if (bmp) { draw_cached(bmp, w, h, x, y, to_right, pal, zmask, mpitch, left); continue; }
#endif
        }
        /* Column-major runs, clipped per run: transparent runs are skipped without touching
           pixels, opaque runs are written straight down the column. */
        {
            int ylo = -y, yhi = g.screen_height - y;            /* visible rows of this picture */
            int step = to_right ? 1 : -1, sx = x;
            u8 *colbase = g.fb + (g.screen_top + y) * SCREEN_W + x;
            int col_vis = sx >= 0 && sx < SCREEN_W;
            if (ylo < 0) ylo = 0;
            if (yhi > h) yhi = h;
            col = 0; row = 0;
            while (col < w) {
                int b = *src++;
                color = b >> shr;
                len = b & mask;
                if (!len) len = *src++;
                while (len && col < w) {
                    int n = h - row;
                    if (n > len) n = len;
                    if (color && col_vis) {
                        int y0 = row < ylo ? ylo : row, y1 = row + n > yhi ? yhi : row + n;
                        if (y0 < y1) {
                            u8 c8 = pal[color], *d = colbase + y0 * SCREEN_W;
                            int k = y1 - y0;
                            if (!zmask) {
                                do { *d = c8; d += SCREEN_W; } while (--k);
                            } else {
                                /* walk-behind: skip pixels whose mask bit is set */
                                int rx = sx + left, ry = y + y0;
                                const u8 *m = zmask + ry * mpitch + (rx >> 3);
                                int bit = 0x80 >> (rx & 7);
                                do {
                                    if (!(*m & bit)) *d = c8;
                                    d += SCREEN_W; m += mpitch;
                                } while (--k);
                            }
                        }
                    }
                    row += n;
                    len -= n;
                    if (row >= h) {
                        row = 0;
                        col++;
                        sx += step;
                        colbase += step;
                        col_vis = sx >= 0 && sx < SCREEN_W;
                    }
                }
            }
        }
    }
    a->draw_left = minx; a->draw_right = maxx; a->top = miny; a->bottom = maxy;
}
