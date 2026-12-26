#include "scumm.h"
#include "probe.h"

Probe probe __attribute__((aligned(4))) = { "SCMMPRB1", 0, sizeof(Probe) };
int probe_on;

static void copy_conv(u8 *dst, const u8 *src, int size) {
    static u8 tmp[512];
    int i, j = 0;
    dst[0] = 0;
    if (!src) return;
    text_convert_message(src, tmp, sizeof tmp);
    for (i = 0; tmp[i] && j < size - 1; i++) {
        if (tmp[i] == 0xFF) {                   /* escape: 1 = newline, 2 = keep, 3 = wait */
            int c = tmp[++i];
            if (!c) break;
            if (c == 1 || c == 3) dst[j++] = ' ';
            if (c > 3 && c != 8) i += 2;
            continue;
        }
        dst[j++] = tmp[i];
    }
    dst[j] = 0;
}

/* Names hardly ever change, and converting every object's and verb's name each frame cost the
 * A3020 time. A slot is converted again only when its source string changes
 * (same pointer and checksum); names with escape codes can depend on variables, so those
 * are always converted. */
typedef struct { const u8 *src; u32 sum; } ConvCache;
static ConvCache verb_cache[PROBE_VERBS], obj_cache[PROBE_OBJS];

static void copy_conv_cached(ConvCache *c, u8 *dst, const u8 *src, int size) {
    u32 sum = 0;
    int esc = 0;
    const u8 *q;
    if (src)
        for (q = src; *q; q++) { sum = sum * 31 + *q; if (*q == 0xFF || *q == 0xFE) esc = 1; }
    if (!esc && c->src == src && c->sum == sum && src) return;
    c->src = esc ? 0 : src; c->sum = sum;
    copy_conv(dst, src, size);
}

void probe_update(void) {
    int i, n;
    const u8 *m;
    int ta;
    if (!probe_on) return;
    probe.seq++;
    probe.size = sizeof probe;
    probe.room = g.room;
    probe.camera_x = g.camera_x;
    probe.screen_top = g.screen_top;
    probe.screen_height = g.screen_height;
    probe.room_width = g.room_width;
    probe.room_height = g.room_height;
    probe.mouse_x = g.mouse_x; probe.mouse_y = g.mouse_y; probe.buttons = g.buttons;
    probe.userput = g.userput; probe.cursor_state = g.cursor_state; probe.cutscene_sp = g.cutscene_sp;
    probe.sentence_num = g.sentence_num; probe.talk_delay = g.talk_delay;
    probe.have_msg = g.vars[VAR_HAVE_MSG];
    m = text_current_msg(&ta);
    probe.talk_actor = ta;
    probe.under_mouse = g.vars[VAR_VIRT_MOUSE_X] >= 0 ? find_object(g.vars[VAR_VIRT_MOUSE_X], g.vars[VAR_VIRT_MOUSE_Y]) : 0;
    probe.frame_lo = g.frame & 0xFFFF; probe.frame_hi = g.frame >> 16;
    memcpy(probe.vars, g.vars, sizeof probe.vars);
    for (i = 0; m[i] && i < 255; i++) probe.msg[i] = m[i];
    probe.msg[i] = 0;
    {   /* strip escapes from the converted message */
        int j = 0;
        for (i = 0; probe.msg[i]; i++) {
            if (probe.msg[i] == 0xFF) { int c = probe.msg[++i]; if (!c) break; if (c == 1 || c == 3) probe.msg[j++] = ' '; if (c > 3 && c != 8) i += 2; continue; }
            probe.msg[j++] = probe.msg[i];
        }
        probe.msg[j] = 0;
    }
    i = verb_slot(100, 0);
    if (i) copy_conv(probe.sentence_line, verb_name(i), sizeof probe.sentence_line);
    else probe.sentence_line[0] = 0;
    for (i = 0; i < NUM_ACTORS; i++) {
        Actor *a = &g.actors[i];
        ProbeActor *p = &probe.actors[i];
        p->x = a->x; p->y = a->y; p->elevation = a->elevation; p->facing = a->facing;
        p->costume = a->costume; p->room = a->room; p->visible = a->visible; p->moving = a->moving;
        p->talkColor = a->talkColor;
        memcpy(p->name, a->name, sizeof p->name - 1); p->name[sizeof p->name - 1] = 0;
    }
    for (i = 1, n = 0; i < NUM_VERBS && n < PROBE_VERBS; i++) {
        Verb *v = &g.verbs[i];
        ProbeVerb *p;
        if (!v->verbid) continue;
        p = &probe.verbs[n++];
        p->id = v->verbid; p->x = v->x; p->y = v->y; p->x2 = v->x2; p->y2 = v->y2;
        p->curmode = v->curmode; p->type = v->type; p->saveid = v->saveid;
        copy_conv_cached(&verb_cache[n - 1], p->name, verb_name(i), sizeof p->name);
    }
    probe.nverbs = n;
    for (i = 1, n = 0; i < NUM_LOCAL_OBJECTS && n < PROBE_OBJS; i++) {
        Object *o = &g.objs[i];
        ProbeObj *p;
        if (!o->id) continue;
        p = &probe.objs[n++];
        p->id = o->id; p->x = o->x; p->y = o->y; p->w = o->width; p->h = o->height;
        p->walk_x = o->walk_x; p->walk_y = o->walk_y;
        p->state = o->state; p->owner = get_owner(o->id); p->parent = o->parent; p->parentstate = o->parentstate;
        p->cls = g.class_data[o->id];
        {   /* the name without get_obj_or_actor_name's search of every object slot */
            const u8 *nm = 0;
            int k;
            for (k = 0; k < NUM_NEWNAMES; k++)
                if (g.newname_obj[k] == o->id) { nm = g.newname[k]; break; }
            if (!nm) { const u8 *oc = g.room_data + o->oc; nm = oc + oc[18]; }
            copy_conv_cached(&obj_cache[n - 1], p->name, nm, sizeof p->name);
        }
    }
    probe.nobjs = n;
    for (i = 0, n = 0; i < NUM_INVENTORY && n < PROBE_INV; i++)
        if (g.inventory[i] && get_owner(g.inventory[i]) == g.vars[VAR_EGO]) probe.inv[n++] = g.inventory[i];
    probe.ninv = n;
    probe.seq2 = probe.seq;
}
