/* Objects, classes, owners, inventory (ScummVM engines/scumm/object.cpp, v4 small-header paths). */
#include "scumm.h"

#define OWNER_ROOM 15
#define CLASS_UNTOUCHABLE 32

int get_owner(int obj) {
    return (obj >= 0 && obj < NUM_GLOBAL_OBJECTS) ? g.owner[obj] : 0;
}

void put_owner(int obj, int owner) {
    if (obj >= 0 && obj < NUM_GLOBAL_OBJECTS) g.owner[obj] = owner;
}

int get_state(int obj) {
    return (obj >= 0 && obj < NUM_GLOBAL_OBJECTS) ? g.state[obj] : 0;
}

void put_state(int obj, int state) {
    if (obj >= 0 && obj < NUM_GLOBAL_OBJECTS) g.state[obj] = state;
}

/* ScummVM getClass/putClass for small-header (v4) games: the engine asks with the v5 class
 * numbers, which v4 data stores elsewhere (untouchable 32 -> 24, player 31 -> 23,
 * x-flip 30 -> 19, y-flip 29 -> 18). */
static int v4_class(int cls) {
    switch (cls) {
    case 32: return 24;
    case 31: return 23;
    case 30: return 19;
    case 29: return 18;
    default: return cls;
    }
}

int get_class(int obj, int cls) {
    cls = v4_class(cls & 0x7F);
    if (obj < 0 || obj >= NUM_GLOBAL_OBJECTS || cls < 1 || cls > 32) return 0;
    return (g.class_data[obj] >> (cls - 1)) & 1;
}

void put_class(int obj, int cls, int set) {
    cls = v4_class(cls & 0x7F);
    if (obj < 0 || obj >= NUM_GLOBAL_OBJECTS || cls < 1 || cls > 32) return;
    if (set) g.class_data[obj] |= 1u << (cls - 1);
    else g.class_data[obj] &= ~(1u << (cls - 1));
    if (obj > 0 && obj < NUM_ACTORS) {
        /* ScummVM Actor::classChanged (v4): 21 = always clip, 22 = ignore boxes */
        if (cls == 21) g.actors[obj].forceClip = set;
        if (cls == 22) g.actors[obj].ignoreBoxes = set;
    }
}

int get_object_index(int obj) {
    int i;
    if (obj < 1) return -1;
    for (i = NUM_LOCAL_OBJECTS - 1; i > 0; i--)
        if (g.objs[i].id == obj) return i;
    return -1;
}

int where_is_object(int obj) {
    int i;
    if (obj < 1 || obj >= NUM_GLOBAL_OBJECTS) return WIO_NOT_FOUND;
    if (g.owner[obj] != OWNER_ROOM) {
        for (i = 0; i < NUM_INVENTORY; i++)
            if (g.inventory[i] == obj) return WIO_INVENTORY;
        return WIO_NOT_FOUND;
    }
    for (i = NUM_LOCAL_OBJECTS - 1; i > 0; i--)
        if (g.objs[i].id == obj) return WIO_ROOM;
    return WIO_NOT_FOUND;
}

const u8 *get_obcd(int obj) {
    int i;
    if (g.owner[obj] != OWNER_ROOM) {
        for (i = 0; i < NUM_INVENTORY; i++)
            if (g.inventory[i] == obj) return g.inventory_code[i];
    }
    i = get_object_index(obj);
    if (i == -1) return 0;
    return g.room_data + g.objs[i].oc;
}

int get_verb_entrypoint(int obj, int entry) {
    const u8 *oc, *v;
    if (where_is_object(obj) == WIO_NOT_FOUND) return 0;
    oc = get_obcd(obj);
    if (!oc) return 0;
    for (v = oc + 19; *v; v += 3)
        if (*v == entry || *v == 0xFF) return rd16(v + 1);
    return 0;
}

/* Parse OC/OI blocks of the current room into g.objs (slots 1..n in OC order). */
void reset_room_objects(void) {
    const u8 *ro = g.room_data + 8, *end = ro + rd32(ro), *b;
    int n = 0, i;
    memset(g.objs, 0, sizeof g.objs);
    for (b = ro + 6; b + 6 <= end; b += rd32(b)) {
        if (b[4] == 'O' && b[5] == 'C') {
            Object *o;
            if (++n >= NUM_LOCAL_OBJECTS) FATAL("too many objects in room %d", g.room);
            o = &g.objs[n];
            o->id = rd16(b + 6);
            o->x = b[9] * 8;
            o->y = (b[10] & 0x7F) * 8;
            o->parentstate = (b[10] & 0x80) ? 1 : 0;
            o->width = b[11] * 8;
            o->parent = b[12];
            o->walk_x = rd16s(b + 13);
            o->walk_y = rd16s(b + 15);
            o->dir = b[17] & 7;
            o->height = b[17] & 0xF8;
            o->oc = b - g.room_data;
        }
    }
    for (b = ro + 6; b + 6 <= end; b += rd32(b)) {
        if (b[4] == 'O' && b[5] == 'I') {
            int id = rd16(b + 6);
            for (i = 1; i <= n; i++)
                if (g.objs[i].id == id) g.objs[i].oi = b - g.room_data;
        }
    }
    g.num_objects_in_room = n;
    update_object_states();
}

void update_object_states(void) {
    int i;
    for (i = 1; i < NUM_LOCAL_OBJECTS; i++)
        if (g.objs[i].id) g.objs[i].state = get_state(g.objs[i].id);
}

const u8 *get_obj_or_actor_name(int obj) {
    int i;
    const u8 *oc;
    if (obj > 0 && obj < NUM_ACTORS) return (const u8 *)g.actors[obj].name;
    for (i = 0; i < NUM_NEWNAMES; i++)
        if (g.newname_obj[i] == obj) return g.newname[i];
    oc = get_obcd(obj);
    if (!oc) return 0;
    return oc + oc[18];
}

void set_object_name(int obj, const u8 *name) {
    int i, n = scumm_str_len(name), slot = -1;
    for (i = 0; i < NUM_NEWNAMES; i++)
        if (g.newname_obj[i] == obj) { slot = i; break; }
    if (slot == -1)
        for (i = 0; i < NUM_NEWNAMES; i++)
            if (!g.newname_obj[i]) { slot = i; break; }
    if (slot == -1) FATAL("too many new names");
    plat_free(g.newname[slot]);
    g.newname[slot] = plat_alloc(n + 1);
    memcpy(g.newname[slot], name, n + 1);
    g.newname_obj[slot] = obj;
}

int get_inventory_count(int owner) {
    int i, n = 0;
    for (i = 0; i < NUM_INVENTORY; i++)
        if (g.inventory[i] && get_owner(g.inventory[i]) == owner) n++;
    return n;
}

int find_inventory(int owner, int idx) {
    int i, count = 1;
    for (i = 0; i < NUM_INVENTORY; i++) {
        int obj = g.inventory[i];
        if (obj && get_owner(obj) == owner && count++ == idx) return obj;
    }
    return 0;
}

void add_object_to_inventory(int obj, int room) {
    int i, idx = get_object_index(obj);
    const u8 *oc;
    u32 size;
    (void)room;
    if (idx == -1) FATAL("addObjectToInventory: %d not in room", obj);
    oc = g.room_data + g.objs[idx].oc;
    size = rd32(oc);
    for (i = 0; i < NUM_INVENTORY; i++)
        if (!g.inventory[i]) {
            g.inventory[i] = obj;
            g.inventory_code[i] = plat_alloc(size);
            memcpy(g.inventory_code[i], oc, size);
            return;
        }
    FATAL("inventory full");
}

int get_object_xy_pos(int obj, int *x, int *y, int *dir) {
    int idx = get_object_index(obj);
    if (idx == -1) return -1;
    *x = g.objs[idx].walk_x;
    *y = g.objs[idx].walk_y;
    *dir = old_dir_to_new(g.objs[idx].dir & 3);
    return 0;
}

/* Position of an object or actor: actors and carried objects report their (owner) actor. */
static int object_or_actor_xy(int obj, int *x, int *y) {
    int dir;
    if (obj > 0 && obj < NUM_ACTORS) { *x = g.actors[obj].x; *y = g.actors[obj].y; return 0; }
    switch (where_is_object(obj)) {
    case WIO_NOT_FOUND:
        return -1;
    case WIO_INVENTORY: {
        int owner = get_owner(obj);
        if (owner > 0 && owner < NUM_ACTORS && g.actors[owner].room == g.room) {
            *x = g.actors[owner].x; *y = g.actors[owner].y; return 0;
        }
        return -1;
    }
    default:
        return get_object_xy_pos(obj, x, y, &dir);
    }
}

int get_obj_x(int obj) {
    int x, y;
    if (obj < 1) return 0;
    if (object_or_actor_xy(obj, &x, &y) == -1) return -1;
    return x;
}

int get_obj_y(int obj) {
    int x, y;
    if (obj < 1) return 0;
    if (object_or_actor_xy(obj, &x, &y) == -1) return -1;
    return y;
}

/* ScummVM getObjActToObjActDist. */
int get_obj_act_dist(int a, int b) {
    int x, y, x2, y2, dx, dy;
    Actor *acta = a > 0 && a < NUM_ACTORS ? &g.actors[a] : 0;
    Actor *actb = b > 0 && b < NUM_ACTORS ? &g.actors[b] : 0;
    if (acta && actb && acta->room == actb->room && acta->room && acta->room != g.room) return 0;
    if (object_or_actor_xy(a, &x, &y) == -1 || object_or_actor_xy(b, &x2, &y2) == -1) return 0xFF;
    /* actor to object: measure to the nearest point the actor could walk to (an exit's walk
       point may lie just outside the walk boxes) */
    if (acta && !actb) actor_adjust_xy(acta, &x2, &y2);
    dx = x2 - x; if (dx < 0) dx = -dx;
    dy = y2 - y; if (dy < 0) dy = -dy;
    return dx > dy ? dx : dy;
}

int find_object(int x, int y) {
    int i, b, a;
    for (i = 1; i < NUM_LOCAL_OBJECTS; i++) {
        Object *o = &g.objs[i];
        if (o->id < 1 || get_class(o->id, CLASS_UNTOUCHABLE)) continue;
        b = i;
        do {
            a = g.objs[b].parentstate;
            b = g.objs[b].parent;
            if (b == 0) {
                if (o->x <= x && o->width + o->x > x && o->y <= y && o->height + o->y > y) return o->id;
                break;
            }
        } while ((g.objs[b].state & 0xF) == a);
    }
    return 0;
}
