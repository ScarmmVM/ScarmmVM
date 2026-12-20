/* Walk boxes (ScummVM engines/scumm/boxes.cpp, small-header v4 paths). */
#include "scumm.h"
#include "box.h"

/* Room box data: count byte + 20-byte boxes (copied so flags can be changed), then the matrix. */
static u8 *boxes;                 /* g.room-local copy */
static u8 *matrix;
static int matrix_size;

typedef struct { int x, y; } Pt;

static struct { int y1, scale1, y2, scale2; } scale_slots[4];

void box_init_room(void) {
    const u8 *ro = g.room_data + 8, *end = ro + rd32(ro);
    const u8 *bx = find_block(ro + 6, end, "BX"), *sa = find_block(ro + 6, end, "SA");
    int i;
    plat_free(boxes); boxes = 0;
    plat_free(matrix); matrix = 0; matrix_size = 0;
    memset(scale_slots, 0, sizeof scale_slots);
    if (bx) {
        int n = bx[6], size = n * 20 + 1, total = rd32(bx) - 6;
        boxes = plat_alloc(size);
        memcpy(boxes, bx + 6, size);
        if (total > size) {
            matrix_size = total - size;
            matrix = plat_alloc(matrix_size);
            memcpy(matrix, bx + 6 + size, matrix_size);
        }
    }
    if (sa && rd32(sa) >= 6 + 32) {
        for (i = 0; i < 4; i++) {
            const u8 *p = sa + 6 + i * 8;
            scale_slots[i].scale1 = rd16(p);
            scale_slots[i].y1 = rd16(p + 2);
            scale_slots[i].scale2 = rd16(p + 4);
            scale_slots[i].y2 = rd16(p + 6);
        }
    }
}

int box_num(void) { return boxes ? boxes[0] : 0; }

static u8 *box_addr(int box) {
    if (!boxes || box == INVALID_BOX) return 0;
    if (boxes[0] == box) box--;                       /* v4 quirk (ScummVM getBoxBaseAddr) */
    if (box < 0 || box >= boxes[0]) return 0;
    return boxes + 1 + box * 20;
}

int box_get_flags(int box) { u8 *b = box_addr(box); return b ? b[17] : 0; }
void box_set_flags(int box, int flags) { u8 *b = box_addr(box); if (b) b[17] = flags; }
int box_get_mask(int box) { u8 *b = box_addr(box); return b ? b[16] : 0; }
void box_set_scale(int box, int scale) { u8 *b = box_addr(box); if (b) wr16(b + 18, scale); }

int box_raw_scale(int box) { u8 *b = box_addr(box); return b ? (int)rd16(b + 18) : 255; }

int box_get_scale(int box, int x, int y) {
    u8 *b = box_addr(box);
    int scale, slot = 0;
    (void)x;
    if (!b) return 255;
    scale = rd16(b + 18);
    if (scale & 0x8000) slot = (scale & 0x7FFF) + 1;
    if (slot) {
        /* scale slots from the SA block: x1 == x2 == 0, so only the y interpolation applies */
        int s = slot - 1;
        if (s > 3 || scale_slots[s].y1 == scale_slots[s].y2) return 255;
        if (y < 0) y = 0;
        scale = (scale_slots[s].scale2 - scale_slots[s].scale1) * (y - scale_slots[s].y1) /
                (scale_slots[s].y2 - scale_slots[s].y1) + scale_slots[s].scale1;
        if (scale < 1) scale = 1;
        if (scale > 255) scale = 255;
    }
    return scale;
}

BoxCoords box_coords(int box) {
    BoxCoords c;
    u8 *b = box_addr(box);
    if (!b) FATAL("box %d out of range", box);
    c.ul.x = rd16s(b);      c.ul.y = rd16s(b + 2);
    c.ur.x = rd16s(b + 4);  c.ur.y = rd16s(b + 6);
    c.lr.x = rd16s(b + 8);  c.lr.y = rd16s(b + 10);
    c.ll.x = rd16s(b + 12); c.ll.y = rd16s(b + 14);
    return c;
}

static int compare_slope(BoxPt p1, BoxPt p2, int x, int y) {
    return (p2.y - p1.y) * (x - p1.x) <= (y - p1.y) * (p2.x - p1.x);
}

int box_check_xy(int box, int x, int y) {
    BoxCoords b;
    if (box < 0 || box == INVALID_BOX || !box_addr(box)) return 0;
    b = box_coords(box);
    if (x < b.ul.x && x < b.ur.x && x < b.lr.x && x < b.ll.x) return 0;
    if (x > b.ul.x && x > b.ur.x && x > b.lr.x && x > b.ll.x) return 0;
    if (y < b.ul.y && y < b.ur.y && y < b.lr.y && y < b.ll.y) return 0;
    if (y > b.ul.y && y > b.ur.y && y > b.lr.y && y > b.ll.y) return 0;
    if (!compare_slope(b.ul, b.ur, x, y)) return 0;
    if (!compare_slope(b.ur, b.lr, x, y)) return 0;
    if (!compare_slope(b.lr, b.ll, x, y)) return 0;
    if (!compare_slope(b.ll, b.ul, x, y)) return 0;
    return 1;
}

static int iabs(int v) { return v < 0 ? -v : v; }

static BoxPt closest_pt_on_line(BoxPt s, BoxPt e, int px, int py) {
    BoxPt r;
    int lxdiff = e.x - s.x, lydiff = e.y - s.y;
    if (e.x == s.x) { r.x = s.x; r.y = py; }
    else if (e.y == s.y) { r.x = px; r.y = s.y; }
    else {
        int dist = lxdiff * lxdiff + lydiff * lydiff, a, b, c;
        if (iabs(lxdiff) > iabs(lydiff)) {
            a = s.x * lydiff / lxdiff;
            b = px * lxdiff / lydiff;
            c = (a + b - s.y + py) * lydiff * lxdiff / dist;
            r.x = c;
            r.y = c * lydiff / lxdiff - a + s.y;
        } else {
            a = s.y * lxdiff / lydiff;
            b = py * lydiff / lxdiff;
            c = (a + b - s.x + px) * lydiff * lxdiff / dist;
            r.x = c * lxdiff / lydiff - a + s.x;
            r.y = c;
        }
    }
    if (iabs(lydiff) < iabs(lxdiff)) {
        if (lxdiff > 0) { if (r.x < s.x) r = s; else if (r.x > e.x) r = e; }
        else { if (r.x > s.x) r = s; else if (r.x < e.x) r = e; }
    } else {
        if (lydiff > 0) { if (r.y < s.y) r = s; else if (r.y > e.y) r = e; }
        else { if (r.y > s.y) r = s; else if (r.y < e.y) r = e; }
    }
    return r;
}

static u32 sqr_dist(int x, int y, BoxPt p) { return (x - p.x) * (x - p.x) + (y - p.y) * (y - p.y); }

u32 box_closest_pt(BoxCoords b, int x, int y, int *ox, int *oy) {
    BoxPt t;
    u32 d, best = 0xFFFFFF;
    t = closest_pt_on_line(b.ul, b.ur, x, y); d = sqr_dist(x, y, t); if (d < best) { best = d; *ox = t.x; *oy = t.y; }
    t = closest_pt_on_line(b.ur, b.lr, x, y); d = sqr_dist(x, y, t); if (d < best) { best = d; *ox = t.x; *oy = t.y; }
    t = closest_pt_on_line(b.lr, b.ll, x, y); d = sqr_dist(x, y, t); if (d < best) { best = d; *ox = t.x; *oy = t.y; }
    t = closest_pt_on_line(b.ll, b.ul, x, y); d = sqr_dist(x, y, t); if (d < best) { best = d; *ox = t.x; *oy = t.y; }
    return best;
}

int box_quick_reject(BoxCoords b, int x, int y, int threshold) {
    int t;
    t = x - threshold;
    if (t > b.ul.x && t > b.ur.x && t > b.lr.x && t > b.ll.x) return 1;
    t = x + threshold;
    if (t < b.ul.x && t < b.ur.x && t < b.lr.x && t < b.ll.x) return 1;
    t = y - threshold;
    if (t > b.ul.y && t > b.ur.y && t > b.lr.y && t > b.ll.y) return 1;
    t = y + threshold;
    if (t < b.ul.y && t < b.ur.y && t < b.lr.y && t < b.ll.y) return 1;
    return 0;
}

int box_next(int from, int to) {
    const u8 *m, *end;
    int i, dest = -1;
    if (from == to) return to;
    if (to == INVALID_BOX) return -1;
    if (from == INVALID_BOX) return to;
    if (!matrix) return -1;
    m = matrix;
    end = matrix + matrix_size;
    if (*m == 0xFF) m++;
    for (i = 0; i < from && m < end; i++) {
        while (m < end && *m != 0xFF) m += 3;
        m++;
    }
    while (m < end && m[0] != 0xFF) {
        if (m[0] <= to && to <= m[1]) dest = (s8)m[2];
        m += 3;
    }
    return dest;
}

#define SWAPI(a, b) do { int _t = (a); (a) = (b); (b) = _t; } while (0)

static void rotate(BoxCoords *b) {
    BoxPt t = b->ul;
    b->ul = b->ur; b->ur = b->lr; b->lr = b->ll; b->ll = t;
}

static int boxes_neighbors(int b1, int b2) {
    BoxCoords box, box2;
    int j, k;
    if ((box_get_flags(b1) & BOX_INVISIBLE) || (box_get_flags(b2) & BOX_INVISIBLE)) return 0;
    box2 = box_coords(b1);
    box = box_coords(b2);
    for (j = 0; j < 4; j++) {
        for (k = 0; k < 4; k++) {
            if (box2.ur.x == box2.ul.x && box.ul.x == box2.ul.x && box.ur.x == box2.ul.x) {
                int s2 = 0, s1 = 0;
                if (box2.ur.y < box2.ul.y) { s2 = 1; SWAPI(box2.ur.y, box2.ul.y); }
                if (box.ur.y < box.ul.y) { s1 = 1; SWAPI(box.ur.y, box.ul.y); }
                if (!(box.ur.y < box2.ul.y || box.ul.y > box2.ur.y ||
                      ((box.ul.y == box2.ur.y || box.ur.y == box2.ul.y) && box2.ur.y != box2.ul.y && box.ul.y != box.ur.y)))
                    return 1;
                if (s2) SWAPI(box2.ur.y, box2.ul.y);
                if (s1) SWAPI(box.ur.y, box.ul.y);
            }
            if (box2.ur.y == box2.ul.y && box.ul.y == box2.ul.y && box.ur.y == box2.ul.y) {
                int s2 = 0, s1 = 0;
                if (box2.ur.x < box2.ul.x) { s2 = 1; SWAPI(box2.ur.x, box2.ul.x); }
                if (box.ur.x < box.ul.x) { s1 = 1; SWAPI(box.ur.x, box.ul.x); }
                if (!(box.ur.x < box2.ul.x || box.ul.x > box2.ur.x ||
                      ((box.ul.x == box2.ur.x || box.ur.x == box2.ul.x) && box2.ur.x != box2.ul.x && box.ul.x != box.ur.x)))
                    return 1;
                if (s2) SWAPI(box2.ur.x, box2.ul.x);
                if (s1) SWAPI(box.ur.x, box.ul.x);
            }
            rotate(&box2);
        }
        rotate(&box);
    }
    return 0;
}

void box_create_matrix(void) {
    int num = box_num(), i, j, k;
    u8 *adj = plat_alloc(64 * 64), *itin = plat_alloc(64 * 64), *m;
    if (num > 64) FATAL("too many boxes (%d)", num);
    for (i = 0; i < num; i++)
        for (j = 0; j < num; j++) {
            if (i == j) { adj[i * 64 + j] = 0; itin[i * 64 + j] = j; }
            else if (boxes_neighbors(i, j)) { adj[i * 64 + j] = 1; itin[i * 64 + j] = j; }
            else { adj[i * 64 + j] = 255; itin[i * 64 + j] = INVALID_BOX; }
        }
    for (k = 0; k < num; k++)
        for (i = 0; i < num; i++)
            for (j = 0; j < num; j++) {
                int dik, dkj;
                if (i == j) continue;
                dik = adj[64 * i + k]; dkj = adj[64 * k + j];
                if (adj[64 * i + j] > dik + dkj) {
                    adj[64 * i + j] = dik + dkj;
                    itin[64 * i + j] = itin[64 * i + k];
                }
            }
    plat_free(matrix);
    matrix = m = plat_alloc(4 * num * num + num + 1);
    for (i = 0; i < num; i++) {
        *m++ = 0xFF;
        for (j = 0; j < num; j++) {
            int it = itin[64 * i + j];
            if (it != INVALID_BOX) {
                *m++ = j;
                while (j < num - 1 && it == itin[64 * i + j + 1]) j++;
                *m++ = j;
                *m++ = it;
            }
        }
    }
    *m++ = 0xFF;
    matrix_size = m - matrix;
    plat_free(adj);
    plat_free(itin);
}

/* Actor::findPathTowards: next point to walk to get from box1 to box3 via box2.
 * Returns 1 if the destination can be reached directly. */
int box_find_path_towards(Actor *a, int box1nr, int box2nr, int box3nr, int *fx, int *fy) {
    BoxCoords box1 = box_coords(box1nr), box2 = box_coords(box2nr);
    int i, j, flag, q, pos;
    for (i = 0; i < 4; i++) {
        for (j = 0; j < 4; j++) {
            if (box1.ul.x == box1.ur.x && box1.ul.x == box2.ul.x && box1.ul.x == box2.ur.x) {
                flag = 0;
                if (box1.ul.y > box1.ur.y) { SWAPI(box1.ul.y, box1.ur.y); flag |= 1; }
                if (box2.ul.y > box2.ur.y) { SWAPI(box2.ul.y, box2.ur.y); flag |= 2; }
                if (box1.ul.y > box2.ur.y || box2.ul.y > box1.ur.y ||
                    ((box1.ur.y == box2.ul.y || box2.ur.y == box1.ul.y) && box1.ul.y != box1.ur.y && box2.ul.y != box2.ur.y)) {
                    if (flag & 1) SWAPI(box1.ul.y, box1.ur.y);
                    if (flag & 2) SWAPI(box2.ul.y, box2.ur.y);
                } else {
                    pos = a->y;
                    if (box2nr == box3nr) {
                        int diffX = a->walkdest_x - a->x, diffY = a->walkdest_y - a->y, boxDiffX = box1.ul.x - a->x;
                        if (diffX != 0) {
                            int t;
                            diffY *= boxDiffX;
                            t = diffY / diffX;
                            if (t == 0 && (diffY <= 0 || diffX <= 0) && (diffY >= 0 || diffX >= 0)) t = -1;
                            pos = a->y + t;
                        }
                    }
                    q = pos;
                    if (q < box2.ul.y) q = box2.ul.y;
                    if (q > box2.ur.y) q = box2.ur.y;
                    if (q < box1.ul.y) q = box1.ul.y;
                    if (q > box1.ur.y) q = box1.ur.y;
                    if (q == pos && box2nr == box3nr) return 1;
                    *fy = q;
                    *fx = box1.ul.x;
                    return 0;
                }
            }
            if (box1.ul.y == box1.ur.y && box1.ul.y == box2.ul.y && box1.ul.y == box2.ur.y) {
                flag = 0;
                if (box1.ul.x > box1.ur.x) { SWAPI(box1.ul.x, box1.ur.x); flag |= 1; }
                if (box2.ul.x > box2.ur.x) { SWAPI(box2.ul.x, box2.ur.x); flag |= 2; }
                if (box1.ul.x > box2.ur.x || box2.ul.x > box1.ur.x ||
                    ((box1.ur.x == box2.ul.x || box2.ur.x == box1.ul.x) && box1.ul.x != box1.ur.x && box2.ul.x != box2.ur.x)) {
                    if (flag & 1) SWAPI(box1.ul.x, box1.ur.x);
                    if (flag & 2) SWAPI(box2.ul.x, box2.ur.x);
                } else {
                    if (box2nr == box3nr) {
                        int diffX = a->walkdest_x - a->x, diffY = a->walkdest_y - a->y, boxDiffY = box1.ul.y - a->y;
                        pos = a->x;
                        if (diffY != 0) pos += diffX * boxDiffY / diffY;
                    } else {
                        pos = a->x;
                    }
                    q = pos;
                    if (q < box2.ul.x) q = box2.ul.x;
                    if (q > box2.ur.x) q = box2.ur.x;
                    if (q < box1.ul.x) q = box1.ul.x;
                    if (q > box1.ur.x) q = box1.ur.x;
                    if (q == pos && box2nr == box3nr) return 1;
                    *fx = q;
                    *fy = box1.ul.y;
                    return 0;
                }
            }
            rotate(&box1);
        }
        rotate(&box2);
    }
    return 0;
}

/* Save game support: the box table and matrix can be changed by scripts (matrixOps). */
void box_save_state(u8 **wp) {
    u32 n = boxes ? boxes[0] * 20 + 1 : 0, m = matrix ? (u32)matrix_size : 0;
    memcpy(*wp, &n, 4); *wp += 4;
    if (n) { memcpy(*wp, boxes, n); *wp += n; }
    memcpy(*wp, &m, 4); *wp += 4;
    if (m) { memcpy(*wp, matrix, m); *wp += m; }
}

void box_load_state(const u8 **rp, const u8 *end) {
    u32 n, m;
    if (*rp + 4 > end) return;
    memcpy(&n, *rp, 4); *rp += 4;
    if (n && *rp + n <= end) {
        plat_free(boxes);
        boxes = plat_alloc(n);
        memcpy(boxes, *rp, n);
        *rp += n;
    }
    if (*rp + 4 > end) return;
    memcpy(&m, *rp, 4); *rp += 4;
    if (m && *rp + m <= end) {
        plat_free(matrix);
        matrix = plat_alloc(m);
        memcpy(matrix, *rp, m);
        matrix_size = m;
        *rp += m;
    }
}
