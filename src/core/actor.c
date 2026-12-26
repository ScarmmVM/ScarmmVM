/* Actors (ScummVM engines/scumm/actor.cpp, v4 = class Actor with small-header costumes). */
#include "scumm.h"
#include "box.h"

#define MF_NEW_LEG  1
#define MF_IN_LEG   2
#define MF_TURN     4
#define MF_LAST_LEG 8

static int iabs(int v) { return v < 0 ? -v : v; }

int old_dir_to_new(int d) {
    static const int t[4] = { 270, 90, 180, 0 };
    return t[d & 3];
}

int new_dir_to_old(int dir) {
    if (dir >= 71 && dir <= 109) return 1;
    if (dir >= 109 && dir <= 251) return 2;
    if (dir >= 251 && dir <= 289) return 0;
    return 3;
}

Actor *deref_actor(int n) {
    if (n < 0 || n >= NUM_ACTORS) FATAL("invalid actor %d", n);   /* actor 0 is a valid dummy, as in ScummVM */
    return &g.actors[n];
}

static int in_room(Actor *a) { return a->room == g.room; }
static int actor_num(Actor *a) { return (int)(a - g.actors); }

static void cost_reset(CostumeState *c) {
    c->animCounter = 0;
    c->stopped = 0;
    memset(c->curpos, 0xFF, sizeof c->curpos);
    memset(c->start, 0xFF, sizeof c->start);
    memset(c->end, 0xFF, sizeof c->end);
    memset(c->frame, 0xFF, sizeof c->frame);
}

/* ------------------------------------------------------------------ costume data */
static const u8 *cost_ptr(Actor *a) { return a->costume ? res_costume(a->costume) : 0; }
static int cost_colors(const u8 *co) { return (co[7] & 0x7F) == 0x59 ? 32 : 16; }
static const u8 *cost_anim_cmds(const u8 *co) { return co + rd16(co + 8 + cost_colors(co)); }
static const u8 *cost_data_offsets(const u8 *co) { return co + 8 + cost_colors(co) + 34; }

/* ClassicCostumeLoader::costumeDecodeData */
void costume_decode_data(Actor *a, int frame, u32 usemask) {
    const u8 *co = cost_ptr(a), *r, *cmds;
    u32 mask;
    int anim, i;
    if (!co) return;
    anim = new_dir_to_old(a->facing) + frame * 4;
    if (anim > co[6]) return;
    r = co + rd16(cost_data_offsets(co) + anim * 2);
    if (r == co) return;
    cmds = cost_anim_cmds(co);
    mask = rd16(r); r += 2;
    i = 0;
    do {
        if (mask & 0x8000) {
            u32 j = rd16(r); r += 2;
            if (usemask & 0x8000) {
                if (j == 0xFFFF) {
                    a->cost.curpos[i] = 0xFFFF;
                    a->cost.start[i] = 0;
                    a->cost.frame[i] = anim;
                } else {
                    int extra = *r++, cmd = cmds[j];
                    if (cmd == 0x7A) a->cost.stopped &= ~(1 << i);
                    else if (cmd == 0x79) a->cost.stopped |= 1 << i;
                    else {
                        a->cost.curpos[i] = a->cost.start[i] = j;
                        a->cost.end[i] = j + (extra & 0x7F);
                        if (extra & 0x80) a->cost.curpos[i] |= 0x8000;
                        a->cost.frame[i] = anim;
                    }
                }
            } else if (j != 0xFFFF) {
                r++;
            }
        }
        i++;
        usemask <<= 1;
        mask <<= 1;
    } while (mask & 0xFFFF);
}

static int increase_anim(Actor *a, const u8 *cmds, int slot) {
    int highflag, i, end, code, nc;
    if (a->cost.curpos[slot] == 0xFFFF) return 0;
    highflag = a->cost.curpos[slot] & 0x8000;
    i = a->cost.curpos[slot] & 0x7FFF;
    end = a->cost.end[slot];
    code = cmds[i] & 0x7F;
    for (;;) {
        if (!highflag) { if (i++ >= end) i = a->cost.start[slot]; }
        else { if (i != end) i++; }
        nc = cmds[i];
        if (nc == 0x7C) {
            a->cost.animCounter++;
            if (a->cost.start[slot] != end) continue;
        } else if (nc == 0x78) {
            if (a->cost.start[slot] != end) continue;
        }
        a->cost.curpos[slot] = i | highflag;
        return (cmds[i] & 0x7F) != code;
    }
}

static void animate_costume(Actor *a) {
    const u8 *co;
    int i, r = 0;
    if (!a->costume) return;
    if (++a->animProgress >= a->animSpeed) {
        a->animProgress = 0;
        co = cost_ptr(a);
        for (i = 0; i < 16; i++)
            if (a->cost.curpos[i] != 0xFFFF) r |= increase_anim(a, cost_anim_cmds(co), i);
        if (r) a->needRedraw = 1;
    }
}

/* ------------------------------------------------------------------ animation and direction */
static void start_anim(Actor *a, int f) {
    switch (f) {
    case 0x38: f = a->initFrame; break;
    case 0x39: f = a->walkFrame; break;
    case 0x3A: f = a->standFrame; break;
    case 0x3B: f = a->talkStartFrame; break;
    case 0x3C: f = a->talkStopFrame; break;
    }
    if (in_room(a) && a->costume) {
        a->animProgress = 0;
        a->needRedraw = 1;
        a->cost.animCounter = 0;
        if (f == a->initFrame) cost_reset(&a->cost);
        costume_decode_data(a, f, 0xFFFFFFFF);
        a->frame = f;
    }
}

void actor_animate_frame(Actor *a, int f) { start_anim(a, f); }

static void set_direction(Actor *a, int dir) {
    int i;
    u32 vald;
    dir = (dir + 360) % 360;
    if (a->facing == dir) return;
    a->facing = dir;
    if (!a->costume || !in_room(a)) return;
    for (i = 0; i < 16; i++) {
        vald = a->cost.frame[i];
        if (vald == 0xFFFF) continue;
        if ((int)(vald & 3) == new_dir_to_old(a->facing)) continue;
        costume_decode_data(a, vald >> 2, 0x8000 >> i);
    }
    a->needRedraw = 1;
}

void actor_set_direction(Actor *a, int dir) { set_direction(a, dir); }

void actor_turn_to(Actor *a, int dir) {
    if (dir == -1) return;
    a->targetFacing = dir;
    a->moving = MF_TURN;
}

static void stop_moving(Actor *a) { a->moving = 0; }

static void set_box(Actor *a, int box) {
    a->cur_box = box;
    if (!a->ignoreBoxes && box != INVALID_BOX) {
        int s = box_get_scale(box, a->x, a->y);
        a->scalex = a->scaley = s > 255 ? 255 : s;
    }
}

static int remap_direction(Actor *a, int dir, int walking) {
    int flags, flipX, flipY;
    flags = box_get_flags(a->cur_box);
    flipX = a->walk_deltaXFactor > 0;
    flipY = a->walk_deltaYFactor > 0;
    if ((flags & BOX_XFLIP) || get_class(actor_num(a), 30)) { dir = 360 - dir; flipX = !flipX; }
    if ((flags & BOX_YFLIP) || get_class(actor_num(a), 29)) { dir = 180 - dir; flipY = !flipY; }
    switch (flags & 7) {
    case 1: return walking ? (flipX ? 90 : 270) : (dir == 90 ? 90 : 270);
    case 2: return walking ? (flipY ? 180 : 0) : (dir == 0 ? 0 : 180);
    case 3: return 270;
    case 4: return 90;
    case 5: return 0;
    case 6: return 180;
    }
    return ((dir + 360) % 360) | 0x400;
}

static int update_direction(Actor *a, int walking) {
    static const u8 interp[16] = { 0, 2, 2, 3, 2, 1, 2, 3, 0, 1, 2, 1, 0, 1, 0, 3 };
    int dir = remap_direction(a, a->targetFacing, walking);
    if (dir & 0x400)
        dir = old_dir_to_new(interp[new_dir_to_old(dir & 0x3FF) | (new_dir_to_old(a->facing) << 2)]);
    return dir;
}

static void start_walk_anim(Actor *a, int cmd, int angle) {
    if (angle == -1) angle = a->facing;
    switch (cmd) {
    case 1: set_direction(a, angle); start_anim(a, a->walkFrame); break;
    case 2: set_direction(a, angle); break;
    case 3: actor_turn_to(a, angle); start_anim(a, a->standFrame); break;
    }
}

void actor_animate(Actor *a, int anim) {
    int chore = anim >> 2, dir = old_dir_to_new(anim & 3);
    chore = 0x3F - chore + 2;
    switch (chore) {
    case 2:
        if (in_room(a)) { start_anim(a, a->standFrame); stop_moving(a); }
        break;
    case 3:
        if (in_room(a)) a->moving &= ~MF_TURN;
        set_direction(a, dir);
        break;
    case 4:
        if (in_room(a)) actor_turn_to(a, dir);
        break;
    default:
        start_anim(a, anim);
    }
}

void actor_face_object(Actor *a, int obj) {
    int x2, y2, dir, width = 0;
    if (!in_room(a)) return;
    x2 = get_obj_x(obj);
    y2 = get_obj_y(obj);
    if (x2 == -1) return;
    if (obj > 0 && obj < NUM_ACTORS) width = g.actors[obj].width;
    else { int i = get_object_index(obj); if (i != -1) width = g.objs[i].width; }
    dir = a->x < x2 ? 1 : 0;
    if (iabs(a->x - x2) < width / 2) dir = a->y > y2 ? 3 : 2;
    actor_turn_to(a, old_dir_to_new(dir));
}

/* ------------------------------------------------------------------ placement */
typedef struct { int x, y, box; } AdjustBox;

static int last_valid_x[NUM_ACTORS], last_valid_y[NUM_ACTORS];

static AdjustBox adjust_xy_in_box(Actor *a, int dx, int dy) {
    static const int thresholds[3] = { 30, 80, 0 };
    AdjustBox r;
    int t, n = actor_num(a), box, num;
    u32 best = 0xFFFFFFFF, d;
    r.x = last_valid_x[n]; r.y = last_valid_y[n]; r.box = INVALID_BOX;
    if (a->ignoreBoxes) { r.x = dx; r.y = dy; return r; }
    for (t = 0; t < 3; t++) {
        int threshold = thresholds[t], bestBox = INVALID_BOX;
        num = box_num() - 1;
        if (num < 0) return r;
        best = 0xFFFFFFFF;
        for (box = num; box >= 0; box--) {
            int flags = box_get_flags(box), tx, ty;
            BoxCoords bc;
            if ((flags & BOX_INVISIBLE) && !((flags & BOX_PLAYERONLY) && !get_class(n, 31))) continue;
            bc = box_coords(box);
            if (threshold > 0 && box_quick_reject(bc, dx, dy, threshold)) continue;
            if (box_check_xy(box, dx, dy)) {
                last_valid_x[n] = dx; last_valid_y[n] = dy;
                r.x = dx; r.y = dy; r.box = box;
                return r;
            }
            d = box_closest_pt(bc, dx, dy, &tx, &ty);
            if (d < best) {
                last_valid_x[n] = tx; last_valid_y[n] = ty;
                r.x = tx; r.y = ty;
                if (d == 0) { r.box = box; return r; }
                best = d;
                bestBox = box;
            }
        }
        if (threshold == 0 || (u32)(threshold * threshold) >= best) { r.box = bestBox; return r; }
    }
    return r;
}

/* For object distances (ScummVM getObjActToObjActDist): the point moved into this actor's boxes. */
void actor_adjust_xy(Actor *a, int *x, int *y) {
    AdjustBox r = adjust_xy_in_box(a, *x, *y);
    *x = r.x; *y = r.y;
}

static void adjust_actor_pos(Actor *a) {
    AdjustBox r = adjust_xy_in_box(a, a->x, a->y);
    a->x = r.x; a->y = r.y;
    a->walkbox_dest = r.box;
    set_box(a, r.box);
    a->walkdest_x = -1;
    stop_moving(a);
    if (a->cur_box != INVALID_BOX && (box_get_flags(a->cur_box) & 7)) actor_turn_to(a, a->facing);
}

void actor_show(Actor *a) {
    if (g.room == 0 || a->visible) return;
    adjust_actor_pos(a);
    if (a->costume) res_costume(a->costume);
    if (a->costumeNeedsInit) {
        start_anim(a, a->initFrame);
        a->costumeNeedsInit = 0;
    }
    stop_moving(a);
    a->visible = 1;
    a->needRedraw = 1;
}

void actor_hide(Actor *a) {
    if (!a->visible) return;
    if (a->moving) { stop_moving(a); start_anim(a, a->standFrame); }
    a->visible = 0;
    a->needRedraw = 0;
}

void actor_put(Actor *a, int x, int y, int room) {
    if (a->visible && g.room != room && g.vars[VAR_TALK_ACTOR] == actor_num(a)) stop_talk();
    a->x = x; a->y = y; a->room = room;
    a->needRedraw = 1;
    if (actor_num(a) == g.vars[VAR_EGO]) g.ego_positioned = 1;
    if (a->visible) {
        if (in_room(a)) {
            if (a->moving) { stop_moving(a); start_anim(a, a->standFrame); }
            adjust_actor_pos(a);
        } else {
            actor_hide(a);
        }
    } else if (in_room(a)) {
        actor_show(a);
    }
}

void actor_set_costume(Actor *a, int c) {
    int i;
    a->costumeNeedsInit = 1;
    if (a->visible) {
        actor_hide(a);
        cost_reset(&a->cost);
        a->costume = c;
        actor_show(a);
    } else {
        a->costume = c;
        cost_reset(&a->cost);
    }
    for (i = 0; i < 32; i++) a->palette[i] = 0xFF;
}

void actor_init(Actor *a, int mode) {
    if (mode == -1) {
        memset(a, 0, sizeof *a);
        cost_reset(&a->cost);
        a->walk_point3x = 32000;
    }
    if (mode == 1 || mode == -1) {
        a->costume = 0; a->room = 0; a->x = 0; a->y = 0; a->facing = 180;
    } else if (mode == 2) {
        a->facing = 180;
    }
    a->elevation = 0;
    a->width = 24;
    a->talkColor = 15;
    a->scalex = a->scaley = 0xFF;
    a->targetFacing = a->facing;
    stop_moving(a);
    a->speedx = 8; a->speedy = 2;
    a->animSpeed = 0;
    a->ignoreBoxes = 0;
    a->forceClip = 0;
    a->initFrame = 1; a->walkFrame = 2; a->standFrame = 3; a->talkStartFrame = 4; a->talkStopFrame = 5;
    g.class_data[actor_num(a)] = 0;
}

void actors_init(void) {
    int i;
    for (i = 0; i < NUM_ACTORS; i++) actor_init(&g.actors[i], -1);
}

/* ------------------------------------------------------------------ walking */
static int walk_step(Actor *a) {
    int distX, distY, tmpX, tmpY, next;
    a->needRedraw = 1;
    next = update_direction(a, 1);
    if ((a->walkFrame != a->frame && !(a->moving & MF_IN_LEG)) || a->facing != next)
        start_walk_anim(a, 1, next);
    a->moving |= MF_IN_LEG;
    if (a->cur_box != a->walk_curbox && box_check_xy(a->walk_curbox, a->x, a->y)) set_box(a, a->walk_curbox);
    distX = iabs(a->walk_next_x - a->walk_cur_x);
    distY = iabs(a->walk_next_y - a->walk_cur_y);
    if (iabs(a->x - a->walk_cur_x) >= distX && iabs(a->y - a->walk_cur_y) >= distY) {
        a->moving &= ~MF_IN_LEG;
        return 0;
    }
    tmpX = a->x * 0x10000 + a->walk_xfrac + (a->walk_deltaXFactor >> 8) * a->scalex;
    a->walk_xfrac = (u16)tmpX;
    a->x = tmpX >> 16;
    tmpY = a->y * 0x10000 + a->walk_yfrac + (a->walk_deltaYFactor >> 8) * a->scaley;
    a->walk_yfrac = (u16)tmpY;
    a->y = tmpY >> 16;
    if (iabs(a->x - a->walk_cur_x) > distX) a->x = a->walk_next_x;
    if (iabs(a->y - a->walk_cur_y) > distY) a->y = a->walk_next_y;
    if (a->x == a->walk_next_x && a->y == a->walk_next_y) {
        a->moving &= ~MF_IN_LEG;
        return 0;
    }
    return 1;
}

/* (num << 16) / den without overflow (num, den >= 0, den > 0), negated if neg. Saturates. */
static s32 ratio16(s32 num, s32 den, int neg) {
    s32 q = num / den, r = num % den, v;
    if (q > 0x7FFF) v = 0x7FFFFFFF;
    else v = (q << 16) + (s32)(((u32)r << 16) / (u32)den);
    return neg ? -v : v;
}

static int calc_movement(Actor *a, int nx, int ny) {
    int diffX, diffY;
    s32 dxf, dyf;
    if (a->x == nx && a->y == ny) return 0;
    diffX = nx - a->x;
    diffY = ny - a->y;
    /* ScummVM calcMovementFactor: deltaY = +-speedy << 16, deltaX = deltaY * diffX / diffY,
     * and if that is faster than speedx the other way round. (speed << 16) * diff overflows
     * 32 bits for long legs or big steps (scripts use stepDist 255), so the products are
     * formed as quotient and remainder instead. */
    dyf = a->speedy << 16;
    if (diffY < 0) dyf = -dyf;
    if (diffY != 0) dxf = ratio16(a->speedy * iabs(diffX), iabs(diffY), (diffX < 0) != 0);
    else { dxf = 0x7FFFFFFF; dyf = 0; }
    if ((u32)iabs(dxf / 0x10000) > a->speedx || diffY == 0) {
        dxf = a->speedx << 16;
        if (diffX < 0) dxf = -dxf;
        if (diffX != 0) dyf = ratio16(a->speedx * iabs(diffY), iabs(diffX), (diffY < 0) != 0);
        else { dyf = 0; dxf = 0; }
    }
    a->walk_xfrac = a->walk_yfrac = 0;
    a->walk_cur_x = a->x; a->walk_cur_y = a->y;
    a->walk_next_x = nx; a->walk_next_y = ny;
    a->walk_deltaXFactor = dxf;
    a->walk_deltaYFactor = dyf;
    a->targetFacing = (iabs(diffY) * 3 > iabs(diffX)) ? (dyf > 0 ? 180 : 0) : (dxf > 0 ? 90 : 270);
    return walk_step(a);
}

void actor_start_walk(Actor *a, int x, int y, int dir) {
    AdjustBox r;
    r.x = x; r.y = y; r.box = INVALID_BOX;
    if (!in_room(a)) {
        a->x = r.x; a->y = r.y;
        if (dir != -1) a->facing = dir;
        return;
    }
    if (a->ignoreBoxes) {
        r.box = INVALID_BOX;
        a->cur_box = INVALID_BOX;
    } else {
        if (box_check_xy(a->walkbox_dest, r.x, r.y)) r.box = a->walkbox_dest;
        else r = adjust_xy_in_box(a, r.x, r.y);
        if (a->moving && a->walk_point3valid == (u8)dir && a->walkdest_x == r.x && a->walkdest_y == r.y) return;
    }
    if (scumm_trace_input && a == &g.actors[g.vars[VAR_EGO]]) {
        char b[96];
        fmt(b, sizeof b, "walk ego from %d,%d box %d to %d,%d -> %d,%d box %d", a->x, a->y, a->cur_box, x, y, r.x, r.y, r.box);
        plat_log(b);
    }
    if (a->x == r.x && a->y == r.y) {
        if (dir != a->facing) actor_turn_to(a, dir);
        return;
    }
    a->walkdest_x = r.x;
    a->walkdest_y = r.y;
    a->walkbox_dest = r.box;
    a->walk_point3valid = (u8)dir;              /* walkdata.destdir */
    a->walk_point3x = 32000;
    a->walk_curbox = a->cur_box;
    a->moving = (a->moving & MF_IN_LEG) | MF_NEW_LEG;
}

static void walk_actor(Actor *a) {
    int next_box, fx, fy, destdir = (s8)a->walk_point3valid;
    if (!a->moving) return;
    if (!(a->moving & MF_NEW_LEG)) {
        if ((a->moving & MF_IN_LEG) && walk_step(a)) return;
        if (a->moving & MF_LAST_LEG) {
            a->moving = 0;
            set_box(a, a->walkbox_dest);
            start_anim(a, a->standFrame);
            if (a->targetFacing != destdir && destdir != -1) actor_turn_to(a, destdir);
            return;
        }
        if (a->moving & MF_TURN) {
            int nd = update_direction(a, 0);
            if (a->facing != nd) set_direction(a, nd);
            else a->moving = 0;
            return;
        }
        set_box(a, a->walk_curbox);
        a->moving &= MF_IN_LEG;
    }
    a->moving &= ~MF_NEW_LEG;
    for (;;) {
        if (a->cur_box == INVALID_BOX) {
            set_box(a, a->walkbox_dest);
            a->walk_curbox = a->walkbox_dest;
            break;
        }
        if (a->cur_box == a->walkbox_dest) break;
        next_box = box_next(a->cur_box, a->walkbox_dest);
        if (next_box < 0) {
            a->walkbox_dest = a->cur_box;
            a->moving |= MF_LAST_LEG;
            return;
        }
        a->walk_curbox = next_box;
        if (box_find_path_towards(a, a->cur_box, next_box, a->walkbox_dest, &fx, &fy)) break;
        if (calc_movement(a, fx, fy)) return;
        set_box(a, a->walk_curbox);
    }
    a->moving |= MF_LAST_LEG;
    calc_movement(a, a->walkdest_x, a->walkdest_y);
}

void actors_walk(void) {
    int i;
    for (i = 1; i < NUM_ACTORS; i++)
        if (in_room(&g.actors[i])) walk_actor(&g.actors[i]);
}

void actor_walk_to_actor(int an, int bn, int dist) {
    Actor *a, *b;
    int x, y;
    if (an < 1 || an >= NUM_ACTORS || bn < 1 || bn >= NUM_ACTORS) return;
    a = &g.actors[an]; b = &g.actors[bn];
    if (!in_room(a) || !in_room(b)) return;
    if (dist == 0xFF) {
        dist = a->scalex * a->width / 0xFF;
        dist += (b->scalex * b->width / 0xFF) / 2;
    }
    x = b->x; y = b->y;
    if (x < a->x) x += dist; else x -= dist;
    actor_start_walk(a, x, y, -1);
}

int actor_from_pos(int x, int y) {
    int i;
    for (i = 1; i < NUM_ACTORS; i++) {
        Actor *a = &g.actors[i];
        if (in_room(a) && a->visible && !get_class(i, 32) &&
            x >= a->draw_left && x < a->draw_right && y >= a->top && y <= a->bottom)
            return i;
    }
    return 0;
}

void actors_animate(void) {
    int i;
    for (i = 1; i < NUM_ACTORS; i++) {
        Actor *a = &g.actors[i];
        if (in_room(a) && a->visible) animate_costume(a);
    }
}

/* Draw visible actors in the current room, back to front by y (ScummVM processActors). */
void actors_draw(void) {
    Actor *order[NUM_ACTORS];
    int n = 0, i, j;
    for (i = 1; i < NUM_ACTORS; i++) {
        Actor *a = &g.actors[i];
        if (in_room(a) && a->visible && a->costume) order[n++] = a;
    }
    for (i = 1; i < n; i++)
        for (j = i; j > 0 && order[j - 1]->y > order[j]->y; j--) {
            Actor *t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
        }
    for (i = 0; i < n; i++) costume_draw(order[i]);
}
