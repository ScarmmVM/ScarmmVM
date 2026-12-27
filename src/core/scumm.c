/* Engine start-up and main loop (ScummVM ScummEngine::go / scummLoop, v4 order). */
#include "scumm.h"
#include "probe.h"
#include "watch.h"
#include "box.h"

#define VAR_V5_TALK_STRING_Y 54

int scumm_boot_param;              /* set by the front end before scumm_main() */

/* ScummVM: text slot defaults (scumm.cpp, v4 branch). */
static void reset_strings(void) {
    int i;
    for (i = 0; i < 6; i++) {
        StringTab *st = &g.string[i];
        st->t_xpos = 2; st->t_ypos = 5; st->t_right = SCREEN_W - 1;
        st->t_color = 0xF; st->t_center = 0; st->t_charset = 0; st->t_overhead = 0;
        st->xpos = st->t_xpos; st->ypos = st->t_ypos; st->right = st->t_right;
        st->color = st->t_color;
    }
}

static void reset_vars(void) {
    g.vars[VAR_VIDEOMODE] = 82;                 /* Amiga */
    g.vars[VAR_HEAPSPACE] = 1400;
    g.vars[VAR_FIXEDDISK] = 1;
    g.vars[VAR_MACHINE_SPEED] = 2;
    g.vars[VAR_FADE_DELAY] = 3;
    g.vars[VAR_SOUNDCARD] = 3;                            /* VAR_SOUNDCARD: 3 as ScummVM sets for MI1 Amiga; the
                                                   scripts pick the music numbers by it, and some rooms
                                                   (the SCUMM Bar) only start music when it is >= 3 */
    g.vars[VAR_CHARINC] = 4;
    g.vars[VAR_V5_TALK_STRING_Y] = -0x50;
    g.vars[VAR_CURRENT_LIGHTS] = 1 | 4 | 8;     /* room lights on, actors use base palette + colours */
    g.vars[74] = 1225;                          /* MI1: set by ScummVM resetScummVars */
    g.vars[VAR_TALK_ACTOR] = 0;
}

static void process_input(void) {
    PlatInput in;
    plat_poll(&in);
    if (in.quit) g.quit = 1;
    g.mouse_x = in.mouse_x;
    g.mouse_y = in.mouse_y;
    g.clicked = in.buttons & ~g.last_buttons;    /* new presses this frame */
    g.last_buttons = in.buttons;
    g.key = in.key;
    if (g.key && g.key == g.vars[VAR_MAINMENU_KEY]) { save_menu(); g.key = 0; }
    if (g.key && g.key == g.vars[VAR_CUTSCENEEXIT_KEY]) { abort_cutscene(); g.key = 0; }
    if (g.key == '.') { g.talk_delay = 0; g.key = 0; }       /* v4: '.' always skips a line */
    g.vars[VAR_MOUSE_X] = g.mouse_x;
    g.vars[VAR_MOUSE_Y] = g.mouse_y;
    if (g.mouse_y >= g.screen_top && g.mouse_y < g.screen_top + g.screen_height) {
        g.vars[VAR_VIRT_MOUSE_X] = g.mouse_x + g.camera_x - SCREEN_W / 2;
        g.vars[VAR_VIRT_MOUSE_Y] = g.mouse_y - g.screen_top;
    } else {
        g.vars[VAR_VIRT_MOUSE_X] = -1;
        g.vars[VAR_VIRT_MOUSE_Y] = -1;
    }
}

u32 prof_ms[PROF_N];
static u32 prof_t;
#define PROF(p) do { u32 _n = plat_millis(); prof_ms[p] += _n - prof_t; prof_t = _n; } while (0)

static void scumm_loop(int delta) {
    g.vars[VAR_TIMER] = delta;
    g.vars[VAR_TIMER_TOTAL] += delta;
    g.vars[VAR_TMR_1] += delta;
    g.vars[VAR_TMR_2] += delta;
    g.vars[VAR_TMR_3] += delta;
    if (delta > 15) delta = 15;
    decrease_script_delay(delta);
    g.talk_delay -= delta;
    if (g.talk_delay < 0) g.talk_delay = 0;

    prof_t = plat_millis();
    process_input();
    PROF(PROF_INPUT);
    g.vars[VAR_HAVE_MSG] = text_have_msg();
    g.vars[VAR_CAMERA_POS_X] = g.camera_x;
    sound_update();
    run_all_scripts();
    check_exec_verbs();
    check_and_run_sentence_script();
    PROF(PROF_SCRIPTS);

    if (g.room) {
        actors_walk();
        move_camera();
        update_object_states();
        text_update();
        PROF(PROF_WALK);
        gfx_draw_frame();
        actors_animate();
    } else {
        text_update();
        gfx_draw_frame();
    }
    prof_t = plat_millis();
    if (g.do_effect) { g.do_effect = 0; fx_fade_in(g.new_effect); }
    probe_update();
    if (watch_hook) watch_hook(&watch_desc);    /* an emulator takes the state from outside */
    scumm_present(g.fb);
    PROF(PROF_PRESENT);
    g.camera_last_x = g.camera_x;
    g.frame++;
}

/* Called before a fatal error: where in the scripts were we? */
void scumm_fatal_context(void) {
    if (g.cur != 0xFF && g.code)
        LOG("in script %d (slot %d, where %d) at %x, opcode %x, room %d",
            g.slot[g.cur].number, g.cur, g.slot[g.cur].where, (int)(g.pc - g.code), g.opcode, g.room);
    else
        LOG("outside scripts, room %d", g.room);
}

/* Debug: list running script slots. */
void scumm_dump_state(void) {
    int i;
    LOG("frame %d room %d camera %d have_msg %d talk_delay %d cutscene_sp %d sentence_num %d",
        g.frame, g.room, g.camera_x, g.vars[VAR_HAVE_MSG], g.talk_delay, g.cutscene_sp, g.sentence_num);
    LOG("  game clock %u ms", (unsigned)plat_millis());
    {
        int k = verb_slot(100, 0), j;
        char raw[200], conv[200];
        u8 cb[160];
        if (k) {
            int n = 0;
            for (j = 0; g.verbs[k].name[j] && n < 190; j++)
                n += fmt(raw + n, 200 - n, "%02x ", g.verbs[k].name[j]);
            raw[n] = 0;
            text_convert_message(verb_name(k), cb, sizeof cb);
            for (j = 0; cb[j] && j < 199; j++) conv[j] = cb[j] >= 32 && cb[j] < 127 ? cb[j] : '.';
            conv[j] = 0;
            LOG("  verb 100 slot %d mode %d raw: %s", k, g.verbs[k].curmode, raw);
            LOG("  verb 100 converted: [%s]", conv);
        }
    }
    LOG("  vars 100-112: %d %d %d %d %d %d %d %d %d %d %d %d %d", g.vars[100], g.vars[101], g.vars[102],
        g.vars[103], g.vars[104], g.vars[105], g.vars[106], g.vars[107], g.vars[108], g.vars[109],
        g.vars[110], g.vars[111], g.vars[112]);
    LOG("  mouse %d,%d buttons %d", g.mouse_x, g.mouse_y, g.buttons);
    LOG("  ego %d userput %d cursor %d verbscript %d sentscript %d sentence %d %d %d",
        g.vars[VAR_EGO], g.userput, g.cursor_state, g.vars[VAR_VERB_SCRIPT], g.vars[VAR_SENTENCE_SCRIPT],
        g.sentence_num ? g.sentence[g.sentence_num - 1].verb : 0,
        g.sentence_num ? g.sentence[g.sentence_num - 1].objectA : 0, g.sentence_num ? g.sentence[g.sentence_num - 1].objectB : 0);
    for (i = 0; i < g.cutscene_sp && i < NUM_CUTSCENE; i++)
        LOG("  cutscene %d: script %d data %d", i + 1, g.cutscene_script[i + 1], g.cutscene_data[i + 1]);
    for (i = 0; i < NUM_INVENTORY; i++)
        if (g.inventory[i]) LOG("  inventory %d: object %d owner %d", i, g.inventory[i], get_owner(g.inventory[i]));
    for (i = 1; i < NUM_ACTORS; i++) {
        Actor *a = &g.actors[i];
        if (i == g.vars[VAR_EGO] && !(a->room == g.room && a->visible))
            LOG("  ego actor %d: room %d visible %d at %d,%d costume %d", i, a->room, a->visible, a->x, a->y, a->costume);
        if (a->room == g.room && a->visible)
            LOG("  actor %d: costume %d at %d,%d elev %d box %d scale %d ignoreBoxes %d moving %d dest %d,%d speed %d,%d",
                i, a->costume, a->x, a->y, a->elevation, a->cur_box, a->scalex, a->ignoreBoxes, a->moving,
                a->walkdest_x, a->walkdest_y, a->speedx, a->speedy);
        if (a->room == g.room && a->visible) {
            int l;
            LOG("    facing %d frame %d stopped %x", a->facing, a->frame, a->cost.stopped);
            for (l = 0; l < 16; l++)
                if (a->cost.curpos[l] != 0xFFFF || a->cost.frame[l] != 0xFFFF)
                    LOG("    limb %d: pos %x start %x end %x frame %x", l, a->cost.curpos[l],
                        a->cost.start[l], a->cost.end[l], a->cost.frame[l]);
        }
    }
    for (i = 0; i < box_num(); i++) {
        BoxCoords c = box_coords(i);
        LOG("  box %d flags %x  (%d,%d) (%d,%d) (%d,%d) (%d,%d)", i, box_get_flags(i),
            c.ul.x, c.ul.y, c.ur.x, c.ur.y, c.lr.x, c.lr.y, c.ll.x, c.ll.y);
    }
    for (i = 0; i < NUM_SCRIPT_SLOT; i++) {
        ScriptSlot *s = &g.slot[i];
        if (s->status == ss_dead) continue;
        LOG("  slot %d: script %d where %d status %x offs %x delay %d freeze %d cutscene %d",
            i, s->number, s->where, s->status, (int)s->offs, (int)s->delay, s->freezeCount, s->cutsceneOverride);
    }
    for (i = 0; i < box_num(); i++) {
        char row[200]; int j, n = 0;
        for (j = 0; j < box_num() && n < 190; j++) n += fmt(row + n, 200 - n, "%d ", box_next(i, j));
        row[n] = 0;
        LOG("  box %d flags %x next: %s", i, box_get_flags(i), row);
    }
    for (i = 1; i < NUM_LOCAL_OBJECTS; i++)
        if (g.objs[i].id)
            LOG("  obj %d at %d,%d size %d,%d state %d owner %d class %x", g.objs[i].id, g.objs[i].x, g.objs[i].y,
                g.objs[i].width, g.objs[i].height, g.objs[i].state, get_owner(g.objs[i].id), (int)g.class_data[g.objs[i].id]);
}

void scumm_main(void) {
    s16 args[NUM_SCRIPT_LOCAL];
    u32 next;
    res_init();
    vm_init();
    actors_init();
    text_init();
    sound_init();
    reset_vars();
    g.new_effect = 129;
    fx_reset_shadow();
    reset_strings();
    init_screens(16, 144);
    memset(args, 0, sizeof args);
    /* Boot parameter (ScummVM boot_param): MI1's boot script jumps to a test point when given
       a code (e.g. 2222 = Part II on the ship, or a room number), if debug mode is on. */
    if (scumm_boot_param) {
        args[0] = scumm_boot_param;
        g.vars[VAR_DEBUGMODE] = 1;
    }
    run_script(1, 0, 0, args);
    next = plat_millis();
    while (!g.quit) {
        int delta = g.vars[VAR_TIMER_NEXT];
        if (delta < 1) delta = 1;
        next += delta * 1000 / 60;
        plat_sleep_until(next);
        if ((s32)(plat_millis() - next) > 200) next = plat_millis();   /* don't spiral after a stall */
        plat_frame_start();
        scumm_loop(delta);
    }
    if (g.dump_on_exit) scumm_dump_state();
}
