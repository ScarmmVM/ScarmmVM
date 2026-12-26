/* Rooms, screen layout and camera (ScummVM room.cpp, camera.cpp; v4 paths). */
#include "scumm.h"

enum { CAM_NORMAL = 1, CAM_FOLLOW = 2, CAM_PAN = 3 };
#define LEFT_TRIGGER  10
#define RIGHT_TRIGGER 30

static int camera_moving_to_actor;

void init_screens(int top, int bottom) {
    g.screen_top = top;
    g.screen_height = bottom - top;
    g.full_redraw = 1;
}

static void camera_moved(void) {
    if (g.camera_x < SCREEN_W / 2) g.camera_x = SCREEN_W / 2;
    else if (g.camera_x > g.room_width - SCREEN_W / 2) g.camera_x = g.room_width - SCREEN_W / 2;
    g.vars[VAR_CAMERA_POS_X] = g.camera_x;
}

void set_camera_at(int x) {
    if (g.camera_mode != CAM_FOLLOW || (x - g.camera_x > SCREEN_W / 2) || (g.camera_x - x > SCREEN_W / 2))
        g.camera_x = x;
    g.camera_dest_x = x;
    if (g.camera_x < g.vars[VAR_CAMERA_MIN_X]) g.camera_x = g.vars[VAR_CAMERA_MIN_X];
    if (g.camera_x > g.vars[VAR_CAMERA_MAX_X]) g.camera_x = g.vars[VAR_CAMERA_MAX_X];
    if (g.vars[VAR_SCROLL_SCRIPT]) {
        g.vars[VAR_CAMERA_POS_X] = g.camera_x;
        run_script(g.vars[VAR_SCROLL_SCRIPT], 0, 0, 0);
    }
    if (g.camera_x != g.camera_last_x) stop_talk();
}

void camera_set_at_ex(int x) {
    g.camera_mode = CAM_NORMAL;
    set_camera_at(x);
    camera_moving_to_actor = 0;
}

void camera_pan_to(int x) {
    g.camera_dest_x = x;
    g.camera_mode = CAM_PAN;
    camera_moving_to_actor = 0;
}

static void run_inventory_script(int i) {
    if (g.vars[VAR_INVENTORY_SCRIPT]) {
        s16 args[NUM_SCRIPT_LOCAL];
        memset(args, 0, sizeof args);
        args[0] = i;
        run_script(g.vars[VAR_INVENTORY_SCRIPT], 0, 0, args);
    }
}

void set_camera_follows(Actor *a) {
    int t, i;
    g.camera_mode = CAM_FOLLOW;
    g.camera_follows = (int)(a - g.actors);
    if (a->room != g.room) {
        start_scene(a->room);
        g.camera_mode = CAM_FOLLOW;
        g.camera_x = a->x;
        set_camera_at(g.camera_x);
    }
    t = a->x / 8 - (g.camera_x / 8 - SCREEN_W / 16);
    if (t < LEFT_TRIGGER || t > RIGHT_TRIGGER) set_camera_at(a->x);
    for (i = 1; i < NUM_ACTORS; i++)
        if (g.actors[i].room == g.room) g.actors[i].needRedraw = 1;
    run_inventory_script(0);
}

void actor_follow_camera(int act) {
    int old = g.camera_follows;
    set_camera_follows(deref_actor(act));
    if (g.camera_follows != old) run_inventory_script(0);
    camera_moving_to_actor = 0;
}

void move_camera(void) {
    int pos = g.camera_x, t, snap = g.vars[VAR_CAMERA_FAST_X] != 0;
    Actor *a = 0;
    g.camera_x &= 0xFFF8;
    if (g.camera_x < g.vars[VAR_CAMERA_MIN_X]) {
        if (snap) g.camera_x = g.vars[VAR_CAMERA_MIN_X]; else g.camera_x += 8;
        camera_moved();
        return;
    }
    if (g.camera_x > g.vars[VAR_CAMERA_MAX_X]) {
        if (snap) g.camera_x = g.vars[VAR_CAMERA_MAX_X]; else g.camera_x -= 8;
        camera_moved();
        return;
    }
    if (g.camera_mode == CAM_FOLLOW && g.camera_follows) {
        a = deref_actor(g.camera_follows);
        t = a->x / 8 - (g.camera_x / 8 - SCREEN_W / 16);
        if (t < LEFT_TRIGGER || t > RIGHT_TRIGGER) {
            if (snap) {
                if (t > 35) g.camera_dest_x = a->x + 80;
                if (t < 5) g.camera_dest_x = a->x - 80;
            } else {
                camera_moving_to_actor = 1;
            }
        }
    }
    if (camera_moving_to_actor) {
        a = deref_actor(g.camera_follows);
        g.camera_dest_x = a->x;
    }
    if (g.camera_dest_x < g.vars[VAR_CAMERA_MIN_X]) g.camera_dest_x = g.vars[VAR_CAMERA_MIN_X];
    if (g.camera_dest_x > g.vars[VAR_CAMERA_MAX_X]) g.camera_dest_x = g.vars[VAR_CAMERA_MAX_X];
    if (snap) {
        g.camera_x = g.camera_dest_x;
    } else {
        if (g.camera_x < g.camera_dest_x) g.camera_x += 8;
        if (g.camera_x > g.camera_dest_x) g.camera_x -= 8;
    }
    if (camera_moving_to_actor && a && g.camera_x / 8 == a->x / 8) camera_moving_to_actor = 0;
    camera_moved();
    if (g.vars[VAR_SCROLL_SCRIPT] && pos != g.camera_x) {
        g.vars[VAR_CAMERA_POS_X] = g.camera_x;
        run_script(g.vars[VAR_SCROLL_SCRIPT], 0, 0, 0);
    }
}

/* Parse the RO block's sub-blocks we need at room entry. */
static void setup_room_blocks(void) {
    const u8 *ro = g.room_data + 8, *end = ro + rd32(ro), *b;
    memset(g.local_script_offs, 0, sizeof g.local_script_offs);
    g.encd_offs = g.excd_offs = 0;
    for (b = ro + 6; b + 6 <= end; b += rd32(b)) {
        if (rd32(b) < 6) FATAL("room %d: bad block", g.room);
        if (b[4] == 'H' && b[5] == 'D') {
            g.room_width = rd16(b + 6);
            g.room_height = rd16(b + 8);
        } else if (b[4] == 'E' && b[5] == 'N') {
            g.encd_offs = (b + 6) - g.room_data;
        } else if (b[4] == 'E' && b[5] == 'X') {
            g.excd_offs = (b + 6) - g.room_data;
        } else if (b[4] == 'L' && b[5] == 'S') {
            int n = b[6];
            if (n >= 200) g.local_script_offs[n - 200] = (b + 7) - g.room_data;
        }
    }
}

/* Reload the current room's data (after loading a save game): no exit/entry scripts. */
void room_reload(void) {
    int i;
    g.room_data = res_load_room_file(g.room_resource, &g.room_size);
    setup_room_blocks();
    memcpy(g.room_palette_map, g.palettes[g.room_resource] + 48, 32);
    gfx_decode_room();
    box_init_room();
    reset_room_objects();
    for (i = 1; i < NUM_ACTORS; i++) g.actors[i].needRedraw = 1;
}

void start_scene(int room) {
    int i;
    if (g.trace) LOG("startScene %d", room);
    stop_talk();
    fx_fade_out(g.switch_effect2);
    g.new_effect = g.switch_effect;
    if (g.cur != 0xFF) {
        ScriptSlot *s = &g.slot[g.cur];
        if (s->where == WIO_ROOM || s->where == WIO_FLOBJECT || s->where == WIO_LOCAL) g.cur = 0xFF;
    }
    run_exit_script();
    kill_scripts_and_resources();
    for (i = 1; i < NUM_ACTORS; i++) actor_hide(&g.actors[i]);

    g.vars[VAR_ROOM] = room;
    g.full_redraw = 1;
    fx_reset_shadow();
    text_clear_strings();                   /* printed text (e.g. the recipe) belongs to the old screen */
    g.do_effect = 1;
    g.room = room;
    /* pseudo rooms (>= 0x80, set up by the pseudoRoom opcode) share another room's data */
    g.room_resource = room >= 0x80 ? resource_mapper[room & 0x7F] : room;
    g.vars[VAR_ROOM_RESOURCE] = g.room_resource;

    plat_free(g.room_data);
    g.room_data = 0;
    plat_free(g.room_pixels);
    g.room_pixels = 0;
    memset(g.objs, 0, sizeof g.objs);
    g.num_objects_in_room = 0;

    if (room == 0) {
        g.encd_offs = g.excd_offs = 0;
        g.room_width = SCREEN_W;
        g.room_height = 0;
        return;
    }
    g.room_data = res_load_room_file(g.room_resource, &g.room_size);
    setup_room_blocks();
    memcpy(g.room_palette_map, g.palettes[g.room_resource] + 48, 32);
    gfx_decode_room();
    box_init_room();
    reset_room_objects();

    g.vars[VAR_CAMERA_MIN_X] = SCREEN_W / 2;
    g.vars[VAR_CAMERA_MAX_X] = g.room_width - SCREEN_W / 2;
    g.camera_mode = CAM_NORMAL;
    g.camera_x = g.camera_dest_x = SCREEN_W / 2;

    for (i = 1; i < NUM_ACTORS; i++)
        if (g.actors[i].room == room) actor_show(&g.actors[i]);

    g.ego_positioned = 0;
    run_entry_script();
}
