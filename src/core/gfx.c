/* Room/object decoding and frame composition. Graphics are pre-mapped to VIDC pixel bytes
 * with the room's palette map, so drawing them is a plain copy. */
#include "scumm.h"
#include "box.h"

static u8 *obj_pixels[NUM_LOCAL_OBJECTS];      /* decoded object images (pixel bytes), per room */

/* Walk-behind masks (Z-planes): 1 bit per pixel, MSB = leftmost, one byte per 8-pixel strip.
 * room_mask: the room's own planes; eff_mask: with drawn objects' planes applied. */
#define MAX_ZPLANES 4
static u8 *room_mask[MAX_ZPLANES], *eff_mask[MAX_ZPLANES];
static int num_zbuf, mask_strips;
static u32 obj_state_sig;                       /* changes when object states change */

/* ScummVM Gdi::decompressMaskImg: column of `height` mask bytes, stride `pitch`. */
static void decode_mask_column(u8 *dst, const u8 *src, int height, int pitch) {
    while (height) {
        int b = *src++;
        if (b & 0x80) {
            int c = *src++;
            b &= 0x7F;
            do { *dst = c; dst += pitch; --height; } while (--b && height);
        } else {
            do { *dst = *src++; dst += pitch; --height; } while (--b && height);
        }
    }
}

/* Decode the z-planes that follow an smap (room BM or object OI) into planes[1..n-1]
 * at strip offset x0 (in strips), rows y0..y0+height. */
static void decode_zplanes(const u8 *smap, u8 **planes, int nstrips, int x0, int y0, int height) {
    const u8 *zp = smap + rd32(smap);
    int i, s;
    for (i = 1; i < num_zbuf; i++) {
        for (s = 0; s < nstrips; s++) {
            u32 offs = rd16(zp + 2 + s * 2);
            u8 *dst = planes[i] + y0 * mask_strips + x0 + s;
            if (x0 + s < 0 || x0 + s >= mask_strips) continue;
            if (offs) decode_mask_column(dst, zp + offs, height, mask_strips);
            else { int h; for (h = 0; h < height; h++) dst[h * mask_strips] = 0; }
        }
        zp += rd16(zp);
    }
}

/* BMCOMP_PIX32 strip (ScummVM Gdi::drawStripEGA with _paletteMod 16), mapped through `map`. */
static const u8 *decode_strip(const u8 *src, u8 *dst, int pitch, int height, const u8 *map) {
    int x = 0, y = 0, z, run, color;
    while (x < 8) {
        color = *src++;
        if (color & 0x80) {
            run = color & 0x3F;
            if (color & 0x40) {
                color = *src++;
                if (run == 0) run = *src++;
                for (z = 0; z < run && x < 8; z++) {
                    dst[y * pitch + x] = map[16 + ((z & 1) ? (color & 0xF) : (color >> 4))];
                    if (++y >= height) { y = 0; x++; }
                }
            } else {
                if (run == 0) run = *src++;
                for (z = 0; z < run && x < 8; z++) {
                    dst[y * pitch + x] = x > 0 ? dst[y * pitch + x - 1] : dst[y * pitch + x];
                    if (++y >= height) { y = 0; x++; }
                }
            }
        } else {
            run = color >> 4;
            if (run == 0) run = *src++;
            for (z = 0; z < run && x < 8; z++) {
                dst[y * pitch + x] = map[16 + (color & 0xF)];
                if (++y >= height) { y = 0; x++; }
            }
        }
    }
    return src;
}

static void decode_smap(const u8 *smap, u8 *dst, int width, int height) {
    int s;
    for (s = 0; s < width / 8; s++) {
        const u8 *p = smap + rd32(smap + 4 + s * 4);
        if (*p != 10) FATAL("room %d: unsupported strip codec %d", g.room, *p);
        decode_strip(p + 1, dst + s * 8, width, height, g.room_palette_map);
    }
}

void gfx_decode_room(void) {
    const u8 *ro = g.room_data + 8, *bm = find_block(ro + 6, ro + rd32(ro), "BM");
    int i;
    for (i = 0; i < NUM_LOCAL_OBJECTS; i++) { plat_free(obj_pixels[i]); obj_pixels[i] = 0; }
    for (i = 0; i < MAX_ZPLANES; i++) {
        plat_free(room_mask[i]); room_mask[i] = 0;
        plat_free(eff_mask[i]); eff_mask[i] = 0;
    }
    num_zbuf = 0;
    g.room_pixels = plat_alloc(g.room_width * g.room_height);
    if (!g.room_pixels) FATAL("out of memory decoding room %d", g.room);
    if (bm && rd32(bm) > 6 + 8) {
        const u8 *smap = bm + 6, *p = smap;
        u32 off = rd32(smap);
        decode_smap(smap, g.room_pixels, g.room_width, g.room_height);
        /* count planes as ScummVM initBGBuffers does (plane 0 is the image itself) */
        while (off && num_zbuf < MAX_ZPLANES && p + off < bm + rd32(bm)) {
            num_zbuf++;
            p += off;
            off = rd16(p);
        }
        mask_strips = g.room_width / 8;
        for (i = 1; i < num_zbuf; i++) {
            room_mask[i] = plat_alloc(mask_strips * g.room_height);
            eff_mask[i] = plat_alloc(mask_strips * g.room_height);
        }
        if (num_zbuf > 1) decode_zplanes(smap, room_mask, mask_strips, 0, 0, g.room_height);
    } else {
        memset(g.room_pixels, g.room_palette_map[0], g.room_width * g.room_height);
    }
    obj_state_sig = 0xFFFFFFFF;
}

static const u8 *object_image(int i) {
    Object *o = &g.objs[i];
    if (!o->oi || !o->width || !o->height) return 0;
    if (rd32(g.room_data + o->oi) <= 8) return 0;
    if (!obj_pixels[i]) {
        obj_pixels[i] = plat_alloc(o->width * o->height);
        decode_smap(g.room_data + o->oi + 8, obj_pixels[i], o->width, o->height);
    }
    return obj_pixels[i];
}

/* Copy a w x h image (room coordinates rx, ry) into the main view. */
static void blit_room(const u8 *img, int rx, int ry, int w, int h) {
    int left = g.camera_x - SCREEN_W / 2, x0 = rx - left, y, x1, x2;
    x1 = x0 < 0 ? 0 : x0;
    x2 = x0 + w > SCREEN_W ? SCREEN_W : x0 + w;
    if (x1 >= x2) return;
    for (y = 0; y < h; y++) {
        int sy = ry + y;
        if (sy < 0 || sy >= g.screen_height || sy >= g.room_height) continue;
        memcpy(g.fb + (g.screen_top + sy) * SCREEN_W + x1, img + y * w + (x1 - x0), x2 - x1);
    }
}

static int object_visible(int i) {
    int k = i, a;
    if (!g.objs[i].id || !(g.objs[i].state & 0xF)) return 0;
    for (;;) {
        a = g.objs[k].parentstate;
        if (!g.objs[k].parent) return 1;
        k = g.objs[k].parent;
        if ((g.objs[k].state & 0xF) != a) return 0;
    }
}

/* Room masks with the z-planes of currently drawn objects applied (rebuilt only on change). */
static void update_masks(void) {
    u32 sig = 0;
    int i, p;
    if (num_zbuf < 2) return;
    for (i = 1; i <= g.num_objects_in_room; i++)       /* visibility and position (drawObject moves) */
        sig = sig * 31 + (object_visible(i) ? i + ((u32)g.objs[i].x << 8) + ((u32)g.objs[i].y << 20) : 0);
    if (sig == obj_state_sig) return;
    obj_state_sig = sig;
    for (p = 1; p < num_zbuf; p++) memcpy(eff_mask[p], room_mask[p], mask_strips * g.room_height);
    for (i = NUM_LOCAL_OBJECTS - 1; i > 0; i--) {
        Object *o = &g.objs[i];
        if (!object_visible(i) || !o->oi || rd32(g.room_data + o->oi) <= 8 || !o->width || !o->height) continue;
        if (o->y + o->height > g.room_height) continue;
        decode_zplanes(g.room_data + o->oi + 8, eff_mask, o->width / 8, o->x / 8, o->y, o->height);
    }
}

/* Mask plane for an actor (ScummVM Actor::drawActorCostume): forceClip, else the box's mask. */
const u8 *gfx_actor_mask(Actor *a, int *pitch) {
    int z;
    *pitch = mask_strips;
    if (a->forceClip > 0) z = a->forceClip;
    else if (get_class((int)(a - g.actors), 20)) z = 0;      /* kObjectClassNeverClip */
    else z = box_get_mask(a->cur_box);
    if (z > num_zbuf - 1) z = num_zbuf - 1;
    return z > 0 ? eff_mask[z] : 0;
}

/* ScummVM drawRoomObjects: reverse slot order, parent chain must agree. */
static void draw_objects(void) {
    int i, k, a;
    update_masks();
    for (i = NUM_LOCAL_OBJECTS - 1; i > 0; i--) {
        Object *o = &g.objs[i];
        const u8 *img;
        if (!o->id || !(o->state & 0xF)) continue;
        k = i;
        for (;;) {
            a = g.objs[k].parentstate;
            if (!g.objs[k].parent) break;
            k = g.objs[k].parent;
            if ((g.objs[k].state & 0xF) != a) { k = -1; break; }
        }
        if (k == -1) continue;
        img = object_image(i);
        if (img) blit_room(img, o->x, o->y, o->width, o->height);
    }
}

void gfx_draw_box(int x, int y, int x2, int y2, int color) { text_fill_rect(x, y, x2, y2, color); }

void gfx_draw_frame(void) {
    u32 t0 = plat_millis(), t1;
    int h = (g.room && g.room_pixels) ? (g.screen_height < g.room_height ? g.screen_height : g.room_height) : 0;
    u8 black = g.room_palette_map[0];
    /* clear only what the room view does not cover */
    memset(g.fb, black, g.screen_top * SCREEN_W);
    memset(g.fb + (g.screen_top + h) * SCREEN_W, black, (SCREEN_H - g.screen_top - h) * SCREEN_W);
    if (h) {
        int left = g.camera_x - SCREEN_W / 2, y;
        for (y = 0; y < h; y++)
            memcpy(g.fb + (g.screen_top + y) * SCREEN_W, g.room_pixels + y * g.room_width + left, SCREEN_W);
        update_object_states();
        draw_objects();
        t1 = plat_millis(); prof_ms[PROF_ROOM] += t1 - t0; t0 = t1;
        actors_draw();
        t1 = plat_millis(); prof_ms[PROF_ACTORS] += t1 - t0; t0 = t1;
    }
    verbs_draw();
    text_draw();
    prof_ms[PROF_TEXT] += plat_millis() - t0;
}
