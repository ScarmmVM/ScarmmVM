/* Verbs and input dispatch (ScummVM verbs.cpp, input.cpp; v4 text verbs). */
#include "scumm.h"

static int verb_over;                           /* slot under the mouse */

int verb_slot(int id, int saveid) {
    int i;
    for (i = 1; i < NUM_VERBS; i++)
        if (g.verbs[i].verbid == id && g.verbs[i].saveid == saveid) return i;
    return 0;
}

void verb_kill(int slot) {
    Verb *v = &g.verbs[slot];
    if (slot == 0) return;
    v->verbid = 0;
    v->curmode = 0;
    v->name[0] = 0;
    plat_free(verb_long_name[slot]);
    verb_long_name[slot] = 0;
    v->saveid = 0;
}

/* Names longer than Verb.name (dialogue choices) are kept whole here; Verb.name keeps the
 * start. Outside Engine so that saves from before it existed still load (saved as an
 * optional section, see save.c). */
u8 *verb_long_name[NUM_VERBS];

const u8 *verb_name(int slot) {
    return verb_long_name[slot] ? verb_long_name[slot] : g.verbs[slot].name;
}

void verb_set_name(int slot, const u8 *s) {
    int n, full;
    plat_free(verb_long_name[slot]);
    verb_long_name[slot] = 0;
    if (!s) { g.verbs[slot].name[0] = 0; return; }
    n = full = scumm_str_len(s);
    if (n > (int)sizeof g.verbs[slot].name - 1) n = sizeof g.verbs[slot].name - 1;
    memcpy(g.verbs[slot].name, s, n);
    g.verbs[slot].name[n] = 0;
    if (full > n && (verb_long_name[slot] = plat_alloc(full + 1))) memcpy(verb_long_name[slot], s, full);
}

void verb_set_object(int room, int obj, int slot) {
    (void)room;
    LOG("verb image: object %d for slot %d (not yet drawn)", obj, slot);
}

void verb_draw(int slot, int mode) { (void)slot; (void)mode; }

int scumm_trace_input;                      /* debugging: log clicks and the ego's walks */

static int find_verb_at(int x, int y) {
    int i;
    for (i = NUM_VERBS - 1; i > 0; i--) {
        Verb *v = &g.verbs[i];
        if (!v->verbid || v->saveid || v->curmode != 1) continue;
        if (y < v->y || y >= v->y2) continue;
        if (x < v->x || x >= v->x2) continue;
        return i;
    }
    return 0;
}

/* Draw all active verbs every frame (text verbs only so far). */
void verbs_draw(void) {
    int i;
    verb_over = find_verb_at(g.mouse_x, g.mouse_y);
    for (i = 1; i < NUM_VERBS; i++) {
        Verb *v = &g.verbs[i];
        int color, w, x;
        u8 msg[256];
        const u8 *p;
        int lines = 1;
        if (!v->verbid || v->saveid || !v->curmode || !v->name[0]) continue;
        color = v->curmode == 2 ? v->dimcolor : (i == verb_over && v->hicolor ? v->hicolor : v->color);
        /* ScummVM drawVerb: names may contain escapes (variables, object names) */
        text_convert_message(verb_name(i), msg, sizeof msg);
        w = text_draw_verb(0, 0, 0, msg, color, v->charset);           /* measure */
        x = v->center ? v->x - w / 2 : v->x;
        text_draw_verb(g.fb, x, v->y, msg, color, v->charset);
        for (p = msg; *p; p++)                                          /* clickable over all lines */
            if ((*p == 0xFF || *p == 0xFE) && p[1]) { if (p[1] == 1 || p[1] == 8) lines++; p++; }
        v->x2 = x + w;
        v->y2 = v->y + text_font_height() * lines;
    }
}

/* ScummVM checkExecVerbs for v4: keys, verb clicks, scene clicks. */
void check_exec_verbs(void) {
    int i, code;
    if (g.userput <= 0) return;
    if (g.key) {
        for (i = 1; i < NUM_VERBS; i++) {
            Verb *v = &g.verbs[i];
            if (v->verbid && v->saveid == 0 && v->curmode == 1 && v->key == g.key) {
                run_input_script(1, v->verbid, 1);
                return;
            }
        }
        run_input_script(4, g.key, 1);
    } else if (g.clicked) {
        int over = find_verb_at(g.mouse_x, g.mouse_y);
        code = (g.clicked & BTN_SELECT) ? 1 : 2;
        if (scumm_trace_input) {
            char b[80];
            fmt(b, sizeof b, "click %d,%d verb %d code %d", g.mouse_x, g.mouse_y, over ? g.verbs[over].verbid : 0, code);
            plat_log(b);
        }
        if (over) run_input_script(1, g.verbs[over].verbid, code);
        else {
            int in_main = g.mouse_y >= g.screen_top && g.mouse_y < g.screen_top + g.screen_height;
            run_input_script(in_main ? 2 : 1, 0, code);
        }
    }
}
