/* Save/load and the F5 menu. The Amiga release draws its save screen in the interpreter
 * (not in scripts), so ScarmmVM provides its own small menu.
 *
 * A save file is: header, the Engine struct (with all pointers ignored on load), then the
 * separately allocated pieces (strings, new object names, inventory code), then the box
 * data of the current room (scripts change box flags). Resource caches stay as they are and
 * the room is reloaded from disk. Saves only load into the same build (struct size check). */
#include "scumm.h"

#define SAVE_MAGIC 0x53435631u            /* "SCV1" */
#define RMAP_MAGIC 0x504D5252u            /* "RRMP": optional trailing resource mapper */
#define VNAM_MAGIC 0x4D414E56u            /* "VNAM": optional trailing long verb names */

u8 resource_mapper[128];
#define MAX_SAVE   (400 * 1024)

static u8 *wp;                            /* write cursor */
static const u8 *rp, *rend;               /* read cursor */

static void put(const void *p, int n) { memcpy(wp, p, n); wp += n; }
static void put32(u32 v) { put(&v, 4); }
static void put_blob(const u8 *p, int n) { put32(p ? n : 0xFFFFFFFFu); if (p) put(p, n); }

static int get(void *p, int n) {
    if (rp + n > rend) return 0;
    memcpy(p, rp, n); rp += n;
    return 1;
}
static u32 get32(void) { u32 v = 0; get(&v, 4); return v; }
static u8 *get_blob(void) {
    u32 n = get32();
    u8 *b;
    if (n == 0xFFFFFFFFu || rp + n > rend) return 0;
    b = plat_alloc(n ? n : 1);
    get(b, n);
    return b;
}

static void save_path(char *buf, int slot) { fmt(buf, 32, "Saves/s%d", slot); }

int save_game(int slot) {
    char name[32];
    u8 *buf = plat_alloc(MAX_SAVE);
    int i, ok;
    if (!buf) return 0;
    wp = buf;
    put32(SAVE_MAGIC);
    put32(sizeof(Engine));
    put(&g, sizeof(Engine));
    for (i = 0; i < NUM_STRINGS; i++) put_blob(g.strings[i], g.strings[i] ? scumm_str_len(g.strings[i]) + 1 : 0);
    for (i = 0; i < NUM_NEWNAMES; i++) put_blob(g.newname[i], g.newname[i] ? scumm_str_len(g.newname[i]) + 1 : 0);
    for (i = 0; i < NUM_INVENTORY; i++) put_blob(g.inventory_code[i], g.inventory_code[i] ? (int)rd32(g.inventory_code[i]) : 0);
    box_save_state(&wp);
    sound_save_state(&wp);
    put32(RMAP_MAGIC);
    put(resource_mapper, sizeof resource_mapper);
    put32(VNAM_MAGIC);
    for (i = 0; i < NUM_VERBS; i++)
        put_blob(verb_long_name[i], verb_long_name[i] ? scumm_str_len(verb_long_name[i]) + 1 : 0);
    save_path(name, slot);
    ok = plat_write(name, buf, wp - buf);
    plat_free(buf);
    return ok;
}

int load_game(int slot) {
    char name[32];
    int size, i;
    u8 *buf;
    Engine keep;
    save_path(name, slot);
    size = plat_file_size(name);
    if (size <= 8) return 0;
    buf = plat_alloc(size);
    if (!buf) return 0;
    plat_read(name, 0, buf, size);
    rp = buf; rend = buf + size;
    if (get32() != SAVE_MAGIC || get32() != sizeof(Engine)) { plat_free(buf); return 0; }

    /* free what the save replaces, keep resource caches */
    for (i = 0; i < NUM_STRINGS; i++) plat_free(g.strings[i]);
    for (i = 0; i < NUM_NEWNAMES; i++) plat_free(g.newname[i]);
    for (i = 0; i < NUM_INVENTORY; i++) plat_free(g.inventory_code[i]);
    plat_free(g.room_data);
    plat_free(g.room_pixels);
    memcpy(&keep, &g, sizeof g);
    get(&g, sizeof g);
    memcpy(g.scripts, keep.scripts, sizeof g.scripts);
    memcpy(g.costumes, keep.costumes, sizeof g.costumes);
    memcpy(g.charsets, keep.charsets, sizeof g.charsets);
    memcpy(g.palettes, keep.palettes, sizeof g.palettes);
    g.room_data = 0; g.room_pixels = 0; g.room_mask = 0;
    g.quit = keep.quit; g.trace = keep.trace; g.dump_on_exit = keep.dump_on_exit;
    g.copy_protection = keep.copy_protection;
    g.vars[VAR_SOUNDCARD] = keep.vars[VAR_SOUNDCARD];   /* a machine setting, not game state */
    for (i = 0; i < NUM_STRINGS; i++) g.strings[i] = get_blob();
    for (i = 0; i < NUM_NEWNAMES; i++) g.newname[i] = get_blob();
    for (i = 0; i < NUM_INVENTORY; i++) g.inventory_code[i] = get_blob();

    /* reload the room without running its scripts, then restore its box data */
    if (g.room) {
        static s16 pos[NUM_LOCAL_OBJECTS][5];   /* id, x, y, walk_x, walk_y as saved */
        int keep_cam = g.camera_x, keep_dest = g.camera_dest_x, j;
        for (i = 0; i < NUM_LOCAL_OBJECTS; i++) {
            pos[i][0] = g.objs[i].id; pos[i][1] = g.objs[i].x; pos[i][2] = g.objs[i].y;
            pos[i][3] = g.objs[i].walk_x; pos[i][4] = g.objs[i].walk_y;
        }
        room_reload();
        /* drawObject can move objects (the forest is built that way): keep the saved positions */
        for (i = 1; i < NUM_LOCAL_OBJECTS; i++)
            for (j = 1; j < NUM_LOCAL_OBJECTS; j++)
                if (g.objs[i].id && g.objs[i].id == pos[j][0]) {
                    g.objs[i].x = pos[j][1]; g.objs[i].y = pos[j][2];
                    g.objs[i].walk_x = pos[j][3]; g.objs[i].walk_y = pos[j][4];
                    break;
                }
        g.camera_x = keep_cam;
        g.camera_dest_x = keep_dest;
    }
    box_load_state(&rp, rend);
    sound_load_state(&rp, rend);
    /* Older saves have no mapper: keep the one the boot script set up this session (it is
       constant in MI1, set once at start-up). */
    if (rend - rp >= 4 + (int)sizeof resource_mapper && get32() == RMAP_MAGIC)
        get(resource_mapper, sizeof resource_mapper);
    for (i = 0; i < NUM_VERBS; i++) { plat_free(verb_long_name[i]); verb_long_name[i] = 0; }
    if (rend - rp >= 4 && get32() == VNAM_MAGIC)
        for (i = 0; i < NUM_VERBS; i++) verb_long_name[i] = get_blob();
    text_reset();
    g.cur = 0xFF;
    g.full_redraw = 1;
    plat_free(buf);
    return 1;
}

/* ------------------------------------------------------------------ the F5 menu */
static int menu_key(void) {
    PlatInput in;
    plat_poll(&in);
    if (in.quit) { g.quit = 1; return 27; }
    return in.key;
}

static void menu_text(int y, const char *s, int color) {
    int w = text_draw_verb(0, 0, 0, (const u8 *)s, color, 2);
    text_draw_verb(g.fb, (SCREEN_W - w) / 2, y, (const u8 *)s, color, 2);
}

static void menu_draw(const char *l1, const char *l2, const char *l3) {
    int y;
    u8 black = g.room_palette_map[0];
    for (y = 60; y < 140; y++) memset(g.fb + y * SCREEN_W + 40, black, SCREEN_W - 80);
    menu_text(70, l1, 15);
    if (l2) menu_text(90, l2, 14);
    if (l3) menu_text(110, l3, 11);
    plat_present(g.fb, g.palettes[g.room_resource]);
}

/* Run the menu modally; the game is paused while it is open. */
void save_menu(void) {
    char msg[48];
    int k, slot;
    for (;;) {
        menu_draw("ScarmmVM", "S: Save   L: Load   Q: Quit", "Escape: back to the game");
        while (!(k = menu_key())) plat_sleep_until(plat_millis() + 20);
        if (k == 27) return;
        if (k == 'q' || k == 'Q') { g.quit = 1; return; }
        if (k == 's' || k == 'S' || k == 'l' || k == 'L') {
            int saving = (k == 's' || k == 'S');
            menu_draw(saving ? "Save to slot 1-9?" : "Load slot 1-9?", "Escape: cancel", 0);
            while (!(k = menu_key())) plat_sleep_until(plat_millis() + 20);
            if (k < '1' || k > '9') continue;
            slot = k - '0';
            if (saving) fmt(msg, sizeof msg, save_game(slot) ? "Saved in slot %d" : "Could not save slot %d", slot);
            else if (load_game(slot)) return;
            else fmt(msg, sizeof msg, "Could not load slot %d", slot);
            menu_draw(msg, "Press a key", 0);
            while (!menu_key()) plat_sleep_until(plat_millis() + 20);
            if (saving) return;
        }
    }
}
