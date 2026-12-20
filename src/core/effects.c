/* Room transition effects and the shadow palette (ScummVM gfx.cpp fadeIn, fadeOut,
 * transitionEffect; script_v5.cpp roomOps SO_ROOM_PALETTE for small-header games).
 *
 * MI1 (Amiga) uses effect 129 (instant) for nearly every room change and effect 1 (iris)
 * twice; setPalColor is used for flashes and a blinking sign. The frame buffer holds pixel
 * bytes that are already mapped through the room's palette, so the shadow palette is
 * applied as a byte translation of the finished frame when it is presented. */
#include "scumm.h"

static const struct { u8 n; s8 delta[16]; u8 strip[16]; } tfx[6] = {
    { 13, { 1, 1, -1, 1,  -1, 1, -1, -1,  1, -1, -1, -1,  1, 1, 1, -1 },          /* iris */
          { 0, 0, 39, 0,  39, 0, 39, 24,  0, 24, 39, 24,  0, 0, 0, 24 } },
    { 25, { 0, 1, 2, 1,  2, 0, 2, 1,  2, 0, 2, 1,  0, 0, 0, 0 },                  /* box wipe from top left */
          { 0, 0, 0, 0,  0, 0, 0, 0,  1, 0, 1, 0,  255, 0, 0, 0 } },
    { 25, { -2, -1, 0, -1,  -2, -1, -2, 0,  -2, -1, -2, 0,  0, 0, 0, 0 },         /* box wipe from bottom right */
          { 39, 24, 39, 24,  39, 24, 39, 24,  38, 24, 38, 24,  255, 0, 0, 0 } },
    { 25, { 0, -1, -2, -1,  -2, 0, -2, -1,  -2, 0, -2, -1,  0, 0, 0, 0 },         /* inverse box wipe */
          { 0, 24, 39, 24,  39, 0, 39, 24,  38, 0, 38, 24,  255, 0, 0, 0 } },
    { 9,  { -1, -1, 1, -1,  -1, 1, 1, 1,  -1, -1, -1, 1,  1, -1, 1, 1 },          /* inverse iris (v1/v2) */
          { 7, 7, 32, 7,  7, 8, 32, 8,  7, 8, 7, 8,  32, 7, 32, 8 } },
    { 16, { 2, 0, 2, 0,  2, 0, 2, 0,  0, 0, 0, 0,  0, 0, 0, 0 },                  /* horizontal wipe */
          { 0, 0, 0, 15,  1, 0, 1, 15,  255, 0, 0, 0,  255, 0, 0, 0 } },
};

/* ------------------------------------------------------------------ shadow palette */
void fx_reset_shadow(void) {
    int i;
    for (i = 0; i < 32; i++) g.shadow[i] = i;
    g.shadow_active = 0;
}

void fx_set_shadow(int from, int to) {
    int i;
    if (to < 0 || to >= 32 || from < 0 || from >= 32) return;
    g.shadow[to] = from;
    g.shadow_active = 0;
    for (i = 0; i < 32; i++) if (g.shadow[i] != i) g.shadow_active = 1;
}

/* Present a full screen buffer, applying the shadow palette if it is in use. */
void scumm_present(u8 *buf) {
    if (g.shadow_active) {
        u8 t[256];
        int i;
        u8 *p = buf, *end = buf + SCREEN_W * SCREEN_H;
        for (i = 0; i < 256; i++) t[i] = i;
        for (i = 0; i < 32; i++) t[g.room_palette_map[i]] = g.room_palette_map[g.shadow[i]];
        while (p < end) { p[0] = t[p[0]]; p[1] = t[p[1]]; p[2] = t[p[2]]; p[3] = t[p[3]]; p += 4; }
    }
    plat_present(buf, g.palettes[g.room_resource]);
}

/* ------------------------------------------------------------------ transitions */
static u8 *shown;          /* what is on screen during an effect */

/* One 8-pixel strip, rows [top, bottom) of the room area: from `src` or black. */
static void put_strip(int strip, int top, int bottom, const u8 *src, u8 black) {
    int y;
    for (y = top; y < bottom; y++) {
        u8 *d = shown + (g.screen_top + y) * SCREEN_W + strip * 8;
        if (src) memcpy(d, src + (g.screen_top + y) * SCREEN_W + strip * 8, 8);
        else memset(d, black, 8);
    }
}

/* ScummVM transitionEffect: reveal (src = new frame) or black out (src = 0) 8x8 cells. */
static void transition(int a, const u8 *src) {
    int delta[16], tab[16], i, j, l, t, r, b;
    int height = g.screen_height < g.room_height ? g.screen_height : g.room_height;
    int bottom = height / 8, delay = g.vars[VAR_FADE_DELAY];
    u8 black = g.room_palette_map[0];
    /* Amiga: whole frames rather than quarter frames */
    delay = (delay / 4 + (delay % 4 > 0)) * 10;
    for (i = 0; i < 16; i++) {
        delta[i] = tfx[a].delta[i];
        j = tfx[a].strip[i];
        tab[i] = j == 24 ? height / 8 - 1 : j;
    }
    for (j = 0; j < tfx[a].n; j++) {
        u32 next = plat_millis() + delay;
        for (i = 0; i < 4; i++) {
            l = tab[i * 4]; t = tab[i * 4 + 1]; r = tab[i * 4 + 2]; b = tab[i * 4 + 3];
            if (t == b) {
                for (; l <= r; l++)
                    if (l >= 0 && l < SCREEN_W / 8 && t >= 0 && t < bottom)
                        put_strip(l, t * 8, (b + 1) * 8 > height ? height : (b + 1) * 8, src, black);
            } else {
                if (l < 0 || l >= SCREEN_W / 8 || b <= t) continue;
                if (b > bottom) b = bottom;
                if (t < 0) t = 0;
                put_strip(l, t * 8, (b + 1) * 8 > height ? height : (b + 1) * 8, src, black);
            }
        }
        for (i = 0; i < 16; i++) tab[i] += delta[i];
        memcpy(g.fb, shown, SCREEN_W * SCREEN_H);       /* scumm_present may translate in place */
        scumm_present(g.fb);
        memcpy(g.fb, shown, SCREEN_W * SCREEN_H);
        plat_sleep_until(next);
    }
}

/* Start of a room change: the screen still shows the old room. */
void fx_fade_out(int effect) {
    if (g.trace) LOG("fx: fade out %d (flag %d) room %d frame %d", effect, g.screen_effect_flag, g.room, g.frame);
    if (g.screen_effect_flag && effect && g.room && g.room_height) {
        if (effect >= 1 && effect <= 6 && (shown = plat_alloc(SCREEN_W * SCREEN_H))) {
            memcpy(shown, g.fb, SCREEN_W * SCREEN_H);
            transition(effect - 1, 0);
            plat_free(shown);
            shown = 0;
        } else {
            /* 129 and the effects MI1 does not use: black at once */
            int h = g.screen_height < g.room_height ? g.screen_height : g.room_height;
            memset(g.fb + g.screen_top * SCREEN_W, g.room_palette_map[0], h * SCREEN_W);
            scumm_present(g.fb);
        }
    }
    g.screen_effect_flag = 0;
}

/* After the first frame of a room is drawn into g.fb (or from oldRoomEffect). The room
 * area on screen is black at this point if fx_fade_out ran. */
void fx_fade_in(int effect) {
    if (g.trace) LOG("fx: fade in %d room %d frame %d", effect, g.room, g.frame);
    if (effect >= 1 && effect <= 6 && g.room && g.room_height) {
        u8 *frame = plat_alloc(SCREEN_W * SCREEN_H);
        shown = plat_alloc(SCREEN_W * SCREEN_H);
        if (frame && shown) {
            int h = g.screen_height < g.room_height ? g.screen_height : g.room_height;
            memcpy(frame, g.fb, SCREEN_W * SCREEN_H);
            memcpy(shown, g.fb, SCREEN_W * SCREEN_H);        /* verbs and text as drawn */
            memset(shown + g.screen_top * SCREEN_W, g.room_palette_map[0], h * SCREEN_W);
            transition(effect - 1, frame);
            memcpy(g.fb, frame, SCREEN_W * SCREEN_H);
        }
        plat_free(frame);
        plat_free(shown);
        shown = 0;
    }
    g.screen_effect_flag = 1;
}
