#include <stddef.h>
#include "scumm.h"
#include "watch.h"

extern u8 text_watch_msg[];           /* text.c: the converted message and the talking actor */
extern int text_watch_actor;

void (*watch_hook)(const WatchDesc *);

#define G(f, n) { #f, &g.f, (n) * sizeof g.f[0] }
#define GS(f)   { #f, &g.f, sizeof g.f }
static const WatchRegion regions[] = {
    GS(room), GS(room_data), GS(room_width), GS(room_height),
    GS(camera_x), GS(screen_top), GS(screen_height),
    GS(mouse_x), GS(mouse_y), GS(buttons), GS(cursor_state), GS(userput),
    GS(cutscene_sp), GS(sentence_num), GS(talk_delay), GS(frame),
    GS(vars), GS(bitvars), GS(class_data), GS(owner),
    GS(objs), GS(actors), GS(verbs),
    GS(inventory), GS(inventory_code), GS(newname_obj), GS(newname), GS(strings),
    { "verb_long_name", verb_long_name, sizeof verb_long_name },
    { "msg", text_watch_msg, 512 },
    { "talking_actor", &text_watch_actor, sizeof(int) },
};

#define F(t, f) { #t "." #f, offsetof(t, f) }
static const WatchField fields[] = {
    { "sizeof.Object", sizeof(Object) }, { "sizeof.Actor", sizeof(Actor) }, { "sizeof.Verb", sizeof(Verb) },
    F(Object, id), F(Object, x), F(Object, y), F(Object, width), F(Object, height),
    F(Object, walk_x), F(Object, walk_y), F(Object, parent), F(Object, parentstate),
    F(Object, state), F(Object, oc),
    F(Actor, x), F(Actor, y), F(Actor, elevation), F(Actor, facing), F(Actor, costume),
    F(Actor, room), F(Actor, visible), F(Actor, moving), F(Actor, talkColor), F(Actor, name),
    F(Verb, verbid), F(Verb, x), F(Verb, y), F(Verb, x2), F(Verb, y2),
    F(Verb, curmode), F(Verb, type), F(Verb, saveid), F(Verb, name),
};

WatchDesc watch_desc = {
    "SCMMWAT1", sizeof regions / sizeof regions[0], sizeof fields / sizeof fields[0], regions, fields
};
