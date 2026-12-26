/* SCUMM v4 opcode handlers (ScummVM engines/scumm/script_v5.cpp + script_v4.cpp). */
#include "scumm.h"

#define P1 0x80
#define P2 0x40
#define P3 0x20

#include "optable.h"

/* ------------------------------------------------------------------ operand fetching */
static int fetch_byte(void) { return *g.pc++; }
static int fetch_word(void) { int w = rd16(g.pc); g.pc += 2; return w; }
static int fetch_sword(void) { int w = rd16s(g.pc); g.pc += 2; return w; }
static int get_var(void) { return read_var(fetch_word()); }
static int vb(int mask) { return (g.opcode & mask) ? get_var() : fetch_byte(); }
static int vw(int mask) { return (g.opcode & mask) ? get_var() : fetch_sword(); }

static void get_result_pos(void) {
    int a;
    g.result_var = fetch_word();
    if (g.result_var & 0x2000) {
        a = fetch_word();
        if (a & 0x2000) g.result_var += read_var(a & ~0x2000);
        else g.result_var += a & 0xFFF;
        g.result_var &= ~0x2000;
    }
}
static void set_result(int v) { write_var(g.result_var, v); }

static int get_word_vararg(s16 *args) {
    int i = 0;
    memset(args, 0, NUM_SCRIPT_LOCAL * sizeof(s16));
    while ((g.opcode = fetch_byte()) != 0xFF) {
        if (i >= NUM_SCRIPT_LOCAL) FATAL("vararg overflow");
        args[i++] = vw(P1);
    }
    return i;
}

static void jump_relative(int cond) {
    int off = fetch_sword();
    if (!cond) g.pc += off;
}

/* Length of an inline string including escapes, excluding the terminator.
 * Escape parameters may contain zero bytes, so never use strlen on script strings. */
int scumm_str_len(const u8 *s);
#define res_str_len scumm_str_len
int scumm_str_len(const u8 *s) {
    int n = 0;
    u8 c;
    while ((c = *s++) != 0) {
        n++;
        if (c == 0xFF) {
            c = *s++; n++;
            if (c != 1 && c != 2 && c != 3 && c != 8) { s += 2; n += 2; }
        }
    }
    return n;
}

static void break_here(void) {
    update_script_ptr();
    g.cur = 0xFF;
}

static void stop_object_code(void) {
    ScriptSlot *s = &g.slot[g.cur];
    if (s->where != WIO_GLOBAL && s->where != WIO_LOCAL) {
        stop_object_script(s->number);
    } else {
        s->number = 0;
        s->status = ss_dead;
    }
    g.cur = 0xFF;
}

void execute_script(void) {
    while (g.cur != 0xFF) {
        g.opcode = fetch_byte();
        g.slot[g.cur].didexec = 1;
        if (g.trace)
            LOG("[%d:%d] %04x %02x", g.cur, g.slot[g.cur].number, (int)(g.pc - 1 - g.code), g.opcode);
        optable[g.opcode]();
    }
}

static void op_invalid(void) {
    FATAL("invalid opcode %x in script %d at %x", g.opcode, g.slot[g.cur].number, (int)(g.pc - g.code - 1));
}

/* ------------------------------------------------------------------ flow control */
static void op_breakHere(void) { break_here(); }
static void op_stopObjectCode(void) { stop_object_code(); }
static void op_jumpRelative(void) { jump_relative(0); }

static void op_startScript(void) {
    int op = g.opcode, script = vb(P1);
    s16 data[NUM_SCRIPT_LOCAL];
    get_word_vararg(data);
    /* As ScummVM does by default for this version (o5_startScript): skip the
       Dial-A-Pirate copy protection script unless explicitly enabled. */
    if (script == 152 && !g.copy_protection) return;
    run_script(script, (op & 0x20) != 0, (op & 0x40) != 0, data);
}

static void op_chainScript(void) {
    s16 vars[NUM_SCRIPT_LOCAL];
    int script = vb(P1), cur = g.cur;
    get_word_vararg(vars);
    g.slot[cur].number = 0;
    g.slot[cur].status = ss_dead;
    g.cur = 0xFF;
    run_script(script, g.slot[cur].freezeResistant, g.slot[cur].recursive, vars);
}

static void op_stopScript(void) {
    int script = vb(P1);
    if (!script) stop_object_code();
    else stop_script(script);
}

static void op_startObject(void) {
    s16 data[NUM_SCRIPT_LOCAL];
    int obj = vw(P1), script = vb(P2);
    get_word_vararg(data);
    run_object_script(obj, script, 0, 0, data);
}

static void op_stopObjectScript(void) { stop_object_script(vw(P1)); }

static void op_freezeScripts(void) {
    int scr = vb(P1);
    if (scr) freeze_scripts(scr);
    else unfreeze_scripts();
}

static void op_isScriptRunning(void) { get_result_pos(); set_result(is_script_running(vb(P1))); }

static void op_delay(void) {
    int d = fetch_byte();
    d |= fetch_byte() << 8;
    d |= fetch_byte() << 16;
    g.slot[g.cur].delay = d;
    g.slot[g.cur].status = ss_paused;
    break_here();
}

static void op_delayVariable(void) {
    g.slot[g.cur].delay = get_var();
    g.slot[g.cur].status = ss_paused;
    break_here();
}

static void op_wait(void) {
    const u8 *old = g.pc - 1;
    g.opcode = fetch_byte();
    switch (g.opcode & 0x1F) {
    case 1: {                                       /* for actor */
        int n = vb(P1);
        Actor *a = (n > 0 && n < NUM_ACTORS) ? &g.actors[n] : 0;
        if (a && a->moving) break;
        return;
    }
    case 2:                                         /* for message */
        if (g.vars[VAR_HAVE_MSG]) break;
        return;
    case 3:                                         /* for camera */
        if (g.camera_x / 8 != g.camera_dest_x / 8) break;
        return;
    case 4:                                         /* for sentence */
        if (g.sentence_num) {
            if (g.sentence[g.sentence_num - 1].freezeCount && !is_script_running(g.vars[VAR_SENTENCE_SCRIPT]))
                return;
        } else {
            int i, inuse = 0;
            for (i = 0; i < NUM_SCRIPT_SLOT; i++)
                if (g.slot[i].number == g.vars[VAR_SENTENCE_SCRIPT]) inuse = 1;
            if (!inuse) return;
        }
        break;
    default:
        FATAL("wait: subop %d", g.opcode & 0x1F);
    }
    g.pc = old;
    break_here();
}

static void op_cutscene(void) {
    s16 args[NUM_SCRIPT_LOCAL];
    int scr = g.cur;
    get_word_vararg(args);
    g.slot[scr].cutsceneOverride++;
    if (++g.cutscene_sp >= NUM_CUTSCENE) FATAL("cutscene stack overflow");
    g.cutscene_data[g.cutscene_sp] = args[0];
    g.cutscene_script[g.cutscene_sp] = 0;
    g.cutscene_ptr[g.cutscene_sp] = 0;
    g.cutscene_script_index = scr;
    if (g.vars[VAR_CUTSCENE_START_SCRIPT]) run_script(g.vars[VAR_CUTSCENE_START_SCRIPT], 0, 0, args);
    g.cutscene_script_index = 0xFF;
}

static void op_endCutscene(void) {
    ScriptSlot *s = &g.slot[g.cur];
    s16 args[NUM_SCRIPT_LOCAL];
    if (s->cutsceneOverride > 0) s->cutsceneOverride--;
    memset(args, 0, sizeof args);
    args[0] = g.cutscene_data[g.cutscene_sp];
    g.vars[VAR_OVERRIDE] = 0;
    if (g.cutscene_ptr[g.cutscene_sp] && s->cutsceneOverride > 0) s->cutsceneOverride--;
    g.cutscene_script[g.cutscene_sp] = 0;
    g.cutscene_ptr[g.cutscene_sp] = 0;
    if (g.cutscene_sp == 0) FATAL("cutscene stack underflow");
    g.cutscene_sp--;
    if (g.vars[VAR_CUTSCENE_END_SCRIPT]) run_script(g.vars[VAR_CUTSCENE_END_SCRIPT], 0, 0, args);
}

void abort_cutscene(void) {
    int idx = g.cutscene_sp;
    u32 offs = g.cutscene_ptr[idx];
    if (offs) {
        ScriptSlot *s = &g.slot[g.cutscene_script[idx]];
        s->offs = offs;
        s->status = ss_running;
        s->freezeCount = 0;
        if (s->cutsceneOverride > 0) s->cutsceneOverride--;
        g.vars[VAR_OVERRIDE] = 1;
        g.cutscene_ptr[idx] = 0;
    }
}

static void op_beginOverride(void) {
    int idx = g.cutscene_sp;
    if (fetch_byte()) {
        g.cutscene_ptr[idx] = g.pc - g.code;
        g.cutscene_script[idx] = g.cur;
        fetch_byte();                               /* skip the following jump (opcode + offset) */
        fetch_word();
    } else {
        g.cutscene_ptr[idx] = 0;
        g.cutscene_script[idx] = 0;
        g.vars[VAR_OVERRIDE] = 0;
    }
}

/* ------------------------------------------------------------------ arithmetic and comparisons */
static void op_move(void) { get_result_pos(); set_result(vw(P1)); }
static void op_add(void) { int a; get_result_pos(); a = vw(P1); set_result(read_var(g.result_var) + a); }
static void op_subtract(void) { int a; get_result_pos(); a = vw(P1); set_result(read_var(g.result_var) - a); }
static void op_multiply(void) { int a; get_result_pos(); a = vw(P1); set_result(read_var(g.result_var) * a); }
static void op_divide(void) {
    int a; get_result_pos(); a = vw(P1);
    set_result(a ? read_var(g.result_var) / a : 0);
}
static void op_and(void) { int a; get_result_pos(); a = vw(P1); set_result(read_var(g.result_var) & a); }
static void op_or(void) { int a; get_result_pos(); a = vw(P1); set_result(read_var(g.result_var) | a); }
static void op_increment(void) { get_result_pos(); set_result(read_var(g.result_var) + 1); }
static void op_decrement(void) { get_result_pos(); set_result(read_var(g.result_var) - 1); }

static void op_setVarRange(void) {
    int a, b;
    get_result_pos();
    a = fetch_byte();
    do {
        b = (g.opcode & 0x80) ? fetch_sword() : fetch_byte();
        set_result(b);
        g.result_var++;
    } while (--a);
}

static void push(int v) { if (g.sp >= VM_STACK) FATAL("stack overflow"); g.stack[g.sp++] = v; }
static int pop(void) { if (!g.sp) FATAL("stack underflow"); return g.stack[--g.sp]; }

static void op_expression(void) {
    int dst, i, a, b;
    g.sp = 0;
    get_result_pos();
    dst = g.result_var;
    while ((g.opcode = fetch_byte()) != 0xFF) {
        switch (g.opcode & 0x1F) {
        case 1: push(vw(P1)); break;
        case 2: b = pop(); a = pop(); push(a + b); break;
        case 3: b = pop(); a = pop(); push(a - b); break;
        case 4: b = pop(); a = pop(); push(a * b); break;
        case 5: b = pop(); a = pop(); push(b ? a / b : 0); break;
        case 6:                                     /* nested opcode whose result is pushed */
            g.opcode = fetch_byte();
            optable[g.opcode]();
            push(g.vars[0]);
            break;
        default:
            FATAL("expression: item %d", g.opcode & 0x1F);
        }
    }
    (void)i;
    g.result_var = dst;
    set_result(pop());
}

static void op_isEqual(void) { int a = (s16)get_var(); int b = (s16)vw(P1); jump_relative(b == a); }
static void op_isNotEqual(void) { int a = (s16)get_var(); int b = (s16)vw(P1); jump_relative(b != a); }
static void op_isGreater(void) { int a = (s16)get_var(); int b = (s16)vw(P1); jump_relative(b > a); }
static void op_isGreaterEqual(void) { int a = (s16)get_var(); int b = (s16)vw(P1); jump_relative(b >= a); }
static void op_isLess(void) { int a = (s16)get_var(); int b = (s16)vw(P1); jump_relative(b < a); }
static void op_isLessEqual(void) { int a = (s16)get_var(); int b = (s16)vw(P1); jump_relative(b <= a); }
static void op_equalZero(void) { jump_relative(get_var() == 0); }
static void op_notEqualZero(void) { jump_relative(get_var() != 0); }

static u32 rnd_state = 0x12345678;
static int random_nr(int max) {
    rnd_state = rnd_state * 1103515245u + 12345u;
    return (int)((rnd_state >> 16) % (unsigned)(max + 1));
}
static void op_getRandomNr(void) { get_result_pos(); set_result(random_nr(vb(P1))); }

/* ------------------------------------------------------------------ objects */
static void op_setState(void) { int obj = vw(P1), st = vb(P2); put_state(obj, st); g.full_redraw = 1; }
static void op_getObjectState(void) { get_result_pos(); set_result(get_state(vw(P1))); }
static void op_ifState(void) { int a = vw(P1), b = vb(P2); jump_relative(get_state(a) == b); }
static void op_ifNotState(void) { int a = vw(P1), b = vb(P2); jump_relative(get_state(a) != b); }
static void op_getObjectOwner(void) { get_result_pos(); set_result(get_owner(vw(P1))); }

/* ScummVM setOwnerOf: owner 0 removes the object from the inventory (clearOwnerOf); in all
 * cases the inventory script then runs, so the list on screen follows the change. */
static void op_setOwnerOf(void) {
    int obj = vw(P1), owner = vb(P2);
    if (owner == 0) {
        int i;
        stop_object_script(obj);             /* ScummVM clearOwnerOf: its code may be running from the inventory copy */
        for (i = 0; i < NUM_INVENTORY; i++)
            if (g.inventory[i] == obj) {
                g.inventory[i] = 0;
                plat_free(g.inventory_code[i]);
                g.inventory_code[i] = 0;
            }
    }
    put_owner(obj, owner);
    g.full_redraw = 1;
    if (g.vars[VAR_INVENTORY_SCRIPT]) {
        s16 args[NUM_SCRIPT_LOCAL];
        memset(args, 0, sizeof args);
        run_script(g.vars[VAR_INVENTORY_SCRIPT], 0, 0, args);
    }
}

static void op_setClass(void) {
    int obj = vw(P1), cls;
    while ((g.opcode = fetch_byte()) != 0xFF) {
        cls = vw(P1);
        if (cls == 0) {
            if (obj < NUM_GLOBAL_OBJECTS) g.class_data[obj] = 0;
            if (obj > 0 && obj < NUM_ACTORS) { g.actors[obj].ignoreBoxes = 0; g.actors[obj].forceClip = 0; }
        } else {
            put_class(obj, cls, (cls & 0x80) != 0);
        }
    }
}

static void op_ifClassOfIs(void) {
    int obj = vw(P1), cls, b, cond = 1;
    while ((g.opcode = fetch_byte()) != 0xFF) {
        cls = vw(P1);
        b = get_class(obj, cls);
        if (((cls & 0x80) && !b) || (!(cls & 0x80) && b)) cond = 0;
    }
    jump_relative(cond);
}

static void op_drawObject(void) {
    int obj = vw(P1), x = vw(P2), y = vw(P3), idx;
    idx = get_object_index(obj);
    if (idx == -1) return;
    if (x != 0xFF) {                                /* "draw at": move it, in 8-pixel units */
        Object *o = &g.objs[idx];
        o->walk_x += x * 8 - o->x; o->x = x * 8;
        o->walk_y += y * 8 - o->y; o->y = y * 8;
    }
    /* v4: make this object visible, turning off others that overlap it (ScummVM o5_drawObject tail) */
    {
        Object *od = &g.objs[idx];
        int i;
        for (i = 1; i <= g.num_objects_in_room; i++) {
            Object *o = &g.objs[i];
            if (o->id && o->id != od->id && o->x == od->x && o->y == od->y &&
                o->width == od->width && o->height == od->height)
                put_state(o->id, 0);
        }
        put_state(obj, 1);
        g.full_redraw = 1;
    }
}

static void op_pickupObject(void) {
    int obj = vw(P1);
    if (obj < 1) FATAL("pickupObject %d", obj);
    if (get_object_index(obj) == -1) return;
    if (where_is_object(obj) == WIO_INVENTORY) return;
    add_object_to_inventory(obj, g.room_resource);
    put_owner(obj, g.vars[VAR_EGO]);
    put_class(obj, 32, 1);                          /* kObjectClassUntouchable */
    put_state(obj, 1);
    g.full_redraw = 1;
    if (g.vars[VAR_INVENTORY_SCRIPT]) {
        s16 args[NUM_SCRIPT_LOCAL];
        memset(args, 0, sizeof args);
        args[0] = 1;
        run_script(g.vars[VAR_INVENTORY_SCRIPT], 0, 0, args);
    }
}

static void op_findObject(void) { int x, y; get_result_pos(); x = vb(P1); y = vb(P2); set_result(find_object(x, y)); }
static void op_findInventory(void) { int x, y; get_result_pos(); x = vb(P1); y = vb(P2); set_result(find_inventory(x, y)); }
static void op_getInventoryCount(void) { get_result_pos(); set_result(get_inventory_count(vb(P1))); }

static void op_setObjectName(void) {
    int obj = vw(P1);
    set_object_name(obj, g.pc);
    g.pc += res_str_len(g.pc) + 1;
}

static void op_getVerbEntrypoint(void) { int a, b; get_result_pos(); a = vw(P1); b = vw(P2); set_result(get_verb_entrypoint(a, b)); }

static void op_doSentence(void) {
    int verb = vb(P1), a, b;
    if (verb == 0xFE) {
        g.sentence_num = 0;
        stop_script(g.vars[VAR_SENTENCE_SCRIPT]);
        g.clicked = 0;
        return;
    }
    a = vw(P2);
    b = vw(P3);
    do_sentence(verb, a, b);
}

/* ------------------------------------------------------------------ rooms and camera */
static void op_loadRoom(void) {
    int room = vb(P1);
    if (room != g.room) start_scene(room);
    g.full_redraw = 1;
}

static void op_loadRoomWithEgo(void) {
    int obj = vw(P1), room = vb(P2), x, y, x2, y2, dir, oldDir;
    Actor *a = deref_actor(g.vars[VAR_EGO]);
    /* ScummVM o5_loadRoomWithEgo: a real put, so the ego is hidden until the new room shows
       him (a costume change during the room change then still gets its init animation) */
    actor_put(a, a->x, a->y, room);
    oldDir = a->facing;
    g.ego_positioned = 0;
    x = fetch_sword();
    y = fetch_sword();
    g.vars[VAR_WALKTO_OBJ] = obj;
    start_scene(a->room);
    g.vars[VAR_WALKTO_OBJ] = 0;
    if (where_is_object(obj) != WIO_ROOM) FATAL("loadRoomWithEgo: object %d not in room %d", obj, g.room);
    if (!g.ego_positioned) {
        get_object_xy_pos(obj, &x2, &y2, &dir);
        actor_put(a, x2, y2, g.room);
        if (a->facing == oldDir) actor_set_direction(a, dir + 180);
    }
    a->moving = 0;
    g.camera_x = g.camera_dest_x = a->x;
    set_camera_follows(a);
    g.full_redraw = 1;
    if (x != -1) actor_start_walk(a, x, y, -1);
}

/* ScummVM o5_pseudoRoom: rooms listed (with bit 7 set) use room i's data. */
static void op_pseudoRoom(void) {
    int i = fetch_byte(), j;
    while ((j = fetch_byte()) != 0)
        if (j >= 0x80) resource_mapper[j & 0x7F] = i;
}

static void op_roomOps(void) {
    int a, b, c, d;
    g.opcode = fetch_byte();
    switch (g.opcode & 0x1F) {
    case 1:                                         /* scroll limits */
        a = vw(P1); b = vw(P2);
        if (a < SCREEN_W / 2) a = SCREEN_W / 2;
        if (b < SCREEN_W / 2) b = SCREEN_W / 2;
        if (a > g.room_width - SCREEN_W / 2) a = g.room_width - SCREEN_W / 2;
        if (b > g.room_width - SCREEN_W / 2) b = g.room_width - SCREEN_W / 2;
        g.vars[VAR_CAMERA_MIN_X] = a;
        g.vars[VAR_CAMERA_MAX_X] = b;
        break;
    case 2: a = vw(P1); b = vw(P2); LOG("roomOps: room color %d %d", a, b); break;
    case 3: a = vw(P1); b = vw(P2); init_screens(a, b); break;
    case 4: a = vw(P1); b = vw(P2); fx_set_shadow(a, b); break;   /* setPalColor: show colour b as a */
    case 5: case 6: break;                          /* shake on/off */
    case 7: a = vb(P1); b = vb(P2); g.opcode = fetch_byte(); c = vb(P1); d = vb(P2);
            g.opcode = fetch_byte(); vb(P2); (void)a; (void)b; (void)c; (void)d; break;
    case 8: a = vb(P1); b = vb(P2); c = vb(P3); (void)a; (void)b; (void)c; break;   /* intensity: TODO */
    case 9: a = vb(P1); b = vb(P2); LOG("roomOps: savegame %d %d (TODO)", a, b); break;
    case 10: a = vw(P1); LOG("roomOps: fade %d", a); g.full_redraw = 1; break;
    case 11: case 12: vw(P1); vw(P2); vw(P3); g.opcode = fetch_byte(); vb(P1); vb(P2); break;
    case 13: case 14: vb(P1); while (fetch_byte()) {} break;
    case 15: vb(P1); g.opcode = fetch_byte(); vb(P1); vb(P2); g.opcode = fetch_byte(); vb(P1); break;
    case 16: vb(P1); vb(P2); break;
    default: FATAL("roomOps: subop %d", g.opcode & 0x1F);
    }
}

static void op_oldRoomEffect(void) {
    g.opcode = fetch_byte();
    if ((g.opcode & 0x1F) == 3) {
        int a = vw(P1);
        if (a) { g.switch_effect = a & 0xFF; g.switch_effect2 = (a >> 8) & 0xFF; }
        else fx_fade_in(g.new_effect);
    }
}

static void op_setCameraAt(void) { camera_set_at_ex(vw(P1)); }
static void op_panCameraTo(void) { camera_pan_to(vw(P1)); }
static void op_actorFollowCamera(void) { actor_follow_camera(vb(P1)); }

static void op_lights(void) {
    int a = vb(P1), b = fetch_byte(), c = fetch_byte();
    (void)b;
    if (c == 0) g.vars[VAR_CURRENT_LIGHTS] = a;     /* c == 1 (flashlight size) is v1/v2 only */
    g.full_redraw = 1;
}

static void op_matrixOps(void) {
    int a, b;
    g.opcode = fetch_byte();
    switch (g.opcode & 0x1F) {
    case 1: a = vb(P1); b = vb(P2); box_set_flags(a, b); break;
    case 2: a = vb(P1); b = vb(P2); box_set_scale(a, b); break;
    case 3: a = vb(P1); b = vb(P2); box_set_scale(a, b); break;
    case 4: box_create_matrix(); break;
    default: FATAL("matrixOps: subop %d", g.opcode & 0x1F);
    }
}

static void op_drawBox(void) {
    int x, y, x2, y2, color;
    x = vw(P1); y = vw(P2);
    g.opcode = fetch_byte();
    x2 = vw(P1); y2 = vw(P2); color = vb(P3);
    gfx_draw_box(x, y, x2, y2, color);
}

/* ------------------------------------------------------------------ actors */
static Actor *actor_arg(int n) { return deref_actor(n); }

static void op_putActor(void) { int a = vb(P1), x = vw(P2), y = vw(P3); Actor *ac = actor_arg(a); actor_put(ac, x, y, ac->room); }
static void op_putActorInRoom(void) {
    int a = vb(P1), room = vb(P2);
    Actor *ac = actor_arg(a);
    if (ac->visible && g.room != room && g.vars[VAR_TALK_ACTOR] == a) stop_talk();
    ac->room = room;
    if (!room) actor_put(ac, 0, 0, 0);
}
static void op_putActorAtObject(void) {
    int a = vb(P1), obj = vw(P2), x = 240, y = 120, dir;
    Actor *ac = actor_arg(a);
    if (where_is_object(obj) != WIO_NOT_FOUND) get_object_xy_pos(obj, &x, &y, &dir);
    actor_put(ac, x, y, ac->room);
}
static void op_walkActorTo(void) { int a = vb(P1), x = vw(P2), y = vw(P3); actor_start_walk(actor_arg(a), x, y, -1); }
static void op_walkActorToObject(void) {
    int a = vb(P1), obj = vw(P2), x, y, dir;
    if (where_is_object(obj) != WIO_NOT_FOUND) {
        get_object_xy_pos(obj, &x, &y, &dir);
        actor_start_walk(actor_arg(a), x, y, dir);
    }
}
static void op_walkActorToActor(void) {
    int a = vb(P1), b = vb(P2), dist = fetch_byte();
    actor_walk_to_actor(a, b, dist);
}
static void op_faceActor(void) { int a = vb(P1), obj = vw(P2); actor_face_object(actor_arg(a), obj); }
static void op_animateActor(void) {
    int a = vb(P1), anim = vb(P2);
    if (a < 1 || a >= NUM_ACTORS) return;
    actor_animate(&g.actors[a], anim);
}
static void op_actorFromPos(void) { int x, y; get_result_pos(); x = vw(P1); y = vw(P2); set_result(actor_from_pos(x, y)); }
static void op_getActorX(void) { get_result_pos(); set_result(get_obj_x(vw(P1))); }
static void op_getActorY(void) { get_result_pos(); set_result(get_obj_y(vw(P1))); }
static void op_getActorRoom(void) { int a; get_result_pos(); a = vb(P1); set_result(a > 0 && a < NUM_ACTORS ? g.actors[a].room : 0); }
static void op_getActorCostume(void) { get_result_pos(); set_result(actor_arg(vb(P1))->costume); }
static void op_getActorElevation(void) { get_result_pos(); set_result(actor_arg(vb(P1))->elevation); }
static void op_getActorFacing(void) { get_result_pos(); set_result(new_dir_to_old(actor_arg(vb(P1))->facing)); }
static void op_getActorMoving(void) { get_result_pos(); set_result(actor_arg(vb(P1))->moving); }
static void op_getActorWalkBox(void) { get_result_pos(); set_result(actor_arg(vb(P1))->cur_box); }
static void op_getActorWidth(void) { get_result_pos(); set_result(actor_arg(vb(P1))->width); }
static void op_getDist(void) { int a, b; get_result_pos(); a = vw(P1); b = vw(P2); set_result(get_obj_act_dist(a, b)); }
static void op_getClosestObjActor(void) {
    int act, obj, d, best = 0xFF, bestd = 0xFF;
    get_result_pos();
    act = vw(P1);
    obj = g.vars[VAR_ACTOR_RANGE_MAX];
    do {
        d = get_obj_act_dist(act, obj);
        if (d < bestd) { bestd = d; best = obj; }
    } while (--obj >= g.vars[VAR_ACTOR_RANGE_MIN]);
    set_result(best);
}
static void op_isActorInBox(void) {
    int a = vb(P1), box = vb(P2);
    Actor *ac = actor_arg(a);
    jump_relative(box_check_xy(box, ac->x, ac->y));
}

static void op_actorOps(void) {
    static const u8 conv[20] = { 1, 0, 0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 20 };
    int act = vb(P1), i, j;
    Actor *a = actor_arg(act);
    while ((g.opcode = fetch_byte()) != 0xFF) {
        g.opcode = (g.opcode & 0xE0) | conv[(g.opcode & 0x1F) - 1];
        switch (g.opcode & 0x1F) {
        case 0: vb(P1); break;
        case 1: actor_set_costume(a, vb(P1)); break;
        case 2: i = vb(P1); j = vb(P2); a->speedx = i; a->speedy = j; break;
        case 3: a->sound = vb(P1); break;
        case 4: a->walkFrame = vb(P1); break;
        case 5: a->talkStartFrame = vb(P1); a->talkStopFrame = vb(P2); break;
        case 6: a->standFrame = vb(P1); break;
        case 7: vb(P1); vb(P2); vb(P3); break;
        case 8: actor_init(a, 0); break;
        case 9: a->elevation = vw(P1); a->needRedraw = 1; break;
        case 10: a->initFrame = 1; a->walkFrame = 2; a->standFrame = 3; a->talkStartFrame = 4; a->talkStopFrame = 5; break;
        case 11: i = vb(P1); j = vb(P2); if (i >= 0 && i < 32) a->palette[i] = j; a->needRedraw = 1; break;
        case 12: a->talkColor = vb(P1); break;
        case 13: {
            int n = res_str_len(g.pc);
            if (n > (int)sizeof a->name - 1) n = sizeof a->name - 1;
            memcpy(a->name, g.pc, n); a->name[n] = 0;
            g.pc += res_str_len(g.pc) + 1;
            break;
        }
        case 14: a->initFrame = vb(P1); break;
        case 16: a->width = vb(P1); break;
        case 17: i = vb(P1); a->scalex = a->scaley = i; a->needRedraw = 1; break;   /* v4: one operand */
        case 18: a->forceClip = 0; break;
        case 19: a->forceClip = vb(P1); break;
        case 20: case 21: a->ignoreBoxes = !(g.opcode & 1); a->forceClip = 0; break;
        case 22: a->animSpeed = vb(P1); a->animProgress = 0; break;
        case 23: vb(P1); break;
        default: FATAL("actorOps: subop %d", g.opcode & 0x1F);
        }
    }
}

/* ------------------------------------------------------------------ text */
static void decode_parse_string(void) {
    int slot;
    StringTab *st;
    switch (g.actor_to_print_for) {
    case 252: slot = 3; break;
    case 253: slot = 2; break;
    case 254: slot = 1; break;
    default: slot = 0;
    }
    st = &g.string[slot];
    st->xpos = st->t_xpos; st->ypos = st->t_ypos; st->right = st->t_right;
    st->color = st->t_color; st->center = st->t_center; st->overhead = st->t_overhead;
    st->charset = st->t_charset;
    while ((g.opcode = fetch_byte()) != 0xFF) {
        switch (g.opcode & 0xF) {
        case 0: st->xpos = vw(P1); st->ypos = vw(P2); st->overhead = 0; break;
        case 1: st->color = vb(P1); break;
        case 2: st->right = vw(P1); break;
        case 3: vw(P1); vw(P2); break;
        case 4: st->center = 1; st->overhead = 0; break;
        case 6: st->center = 0; st->overhead = 0; break;
        case 7: st->overhead = 1; break;
        case 8: vw(P1); vw(P2); break;
        case 15:
            text_print_string(slot, g.pc);
            g.pc += res_str_len(g.pc) + 1;
            return;
        default:
            FATAL("print: subop %d", g.opcode & 0xF);
        }
    }
    st->t_xpos = st->xpos; st->t_ypos = st->ypos; st->t_right = st->right;
    st->t_color = st->color; st->t_center = st->center; st->t_overhead = st->overhead;
    st->t_charset = st->charset;
}

static void op_print(void) { g.actor_to_print_for = vb(P1); decode_parse_string(); }
static void op_printEgo(void) { g.actor_to_print_for = g.vars[VAR_EGO]; decode_parse_string(); }

static void op_stringOps(void) {
    int a, b, c, n;
    g.opcode = fetch_byte();
    switch (g.opcode & 0x1F) {
    case 1:                                         /* load string */
        a = vb(P1);
        n = res_str_len(g.pc) + 1;
        if (a < 0 || a >= NUM_STRINGS) FATAL("string %d", a);
        plat_free(g.strings[a]);
        g.strings[a] = plat_alloc(n);
        memcpy(g.strings[a], g.pc, n);
        g.pc += n;
        break;
    case 2:                                         /* copy string */
        a = vb(P1); b = vb(P2);
        plat_free(g.strings[a]);
        g.strings[a] = 0;
        if (g.strings[b]) {
            n = res_str_len(g.strings[b]) + 1;
            g.strings[a] = plat_alloc(n);
            memcpy(g.strings[a], g.strings[b], n);
        }
        break;
    case 3:                                         /* set string char */
        a = vb(P1); b = vb(P2); c = vb(P3);
        if (g.strings[a]) g.strings[a][b] = c;
        break;
    case 4:                                         /* get string char */
        get_result_pos();
        a = vb(P1); b = vb(P2);
        set_result(g.strings[a] ? g.strings[a][b] : 0);
        break;
    case 5:                                         /* create empty string */
        a = vb(P1); b = vb(P2);
        plat_free(g.strings[a]);
        g.strings[a] = b ? plat_alloc(b) : 0;
        break;
    default:
        FATAL("stringOps: subop %d", g.opcode & 0x1F);
    }
}

static void op_getStringWidth(void) {
    int s;
    get_result_pos();
    s = vb(P1);
    set_result(g.strings[s] ? text_string_width(g.strings[s]) : 0);
}

/* ------------------------------------------------------------------ verbs, cursor, input */
static void op_verbOps(void) {
    int verb = vb(P1), slot = verb_slot(verb, 0), a, b;
    Verb *vs = &g.verbs[slot];
    vs->verbid = verb;
    while ((g.opcode = fetch_byte()) != 0xFF) {
        switch (g.opcode & 0x1F) {
        case 1: a = vw(P1); if (slot) { verb_set_object(g.room_resource, a, slot); vs->type = 1; } break;
        case 2:
            verb_set_name(slot, g.pc);
            g.pc += res_str_len(g.pc) + 1;
            if (slot == 0) vs->name[0] = 0;
            vs->type = 0; vs->imgindex = 0;
            break;
        case 3: vs->color = vb(P1); break;
        case 4: vs->hicolor = vb(P1); break;
        case 5: vs->x = vw(P1); vs->y = vw(P2); break;
        case 6: vs->curmode = 1; break;
        case 7: vs->curmode = 0; break;
        case 8: verb_kill(slot); break;
        case 9:
            slot = verb_slot(verb, 0);
            if (slot == 0) {
                for (slot = 1; slot < NUM_VERBS; slot++)
                    if (g.verbs[slot].verbid == 0) break;
                if (slot == NUM_VERBS) FATAL("too many verbs");
            }
            vs = &g.verbs[slot];
            vs->verbid = verb; vs->color = 2; vs->hicolor = 0; vs->dimcolor = 8; vs->type = 0;
            vs->charset = g.string[0].t_charset; vs->curmode = 0; vs->saveid = 0; vs->key = 0;
            vs->center = 0; vs->imgindex = 0;
            break;
        case 16: vs->dimcolor = vb(P1); break;
        case 17: vs->curmode = 2; break;
        case 18: vs->key = vb(P1); break;
        case 19: vs->center = 1; break;
        case 20:
            a = vw(P1);
            verb_set_name(slot, (a >= 0 && a < NUM_STRINGS) ? g.strings[a] : 0);
            if (slot == 0) vs->name[0] = 0;
            vs->type = 0; vs->imgindex = 0;
            break;
        case 22:
            a = vw(P1); b = vb(P2);
            if (slot && vs->imgindex != a) { verb_set_object(b, a, slot); vs->type = 1; vs->imgindex = a; }
            break;
        case 23: vs->bkcolor = vb(P1); break;
        default: FATAL("verbOps: subop %d", g.opcode & 0x1F);
        }
    }
    verb_draw(slot, 0);
}

static void op_saveRestoreVerbs(void) {
    int a, b, c, slot, slot2;
    g.opcode = fetch_byte();
    a = vb(P1); b = vb(P2); c = vb(P3);
    switch (g.opcode) {
    case 1:
        for (; a <= b; a++) {
            slot = verb_slot(a, 0);
            if (slot && g.verbs[slot].saveid == 0) { g.verbs[slot].saveid = c; verb_draw(slot, 0); }
        }
        break;
    case 2:
        for (; a <= b; a++) {
            slot = verb_slot(a, c);
            if (slot) {
                slot2 = verb_slot(a, 0);
                if (slot2) verb_kill(slot2);
                slot = verb_slot(a, c);
                g.verbs[slot].saveid = 0;
                verb_draw(slot, 0);
            }
        }
        break;
    case 3:
        for (; a <= b; a++) {
            slot = verb_slot(a, c);
            if (slot) verb_kill(slot);
        }
        break;
    default:
        FATAL("saveRestoreVerbs: subop %d", g.opcode);
    }
}

static void op_cursorCommand(void) {
    int i, j, k;
    s16 table[NUM_SCRIPT_LOCAL];
    g.opcode = fetch_byte();
    switch (g.opcode & 0x1F) {
    case 1: g.cursor_state = 1; break;
    case 2: g.cursor_state = 0; break;
    case 3: g.userput = 1; break;
    case 4: g.userput = 0; break;
    case 5: g.cursor_state++; if (g.cursor_state > 1) FATAL("cursor state > 1"); break;
    case 6: g.cursor_state--; break;
    case 7: g.userput++; break;
    case 8: g.userput--; break;
    case 10: i = vb(P1); j = vb(P2); (void)i; (void)j; break;      /* cursor image from charset: TODO */
    case 11: i = vb(P1); j = vb(P2); k = vb(P3); (void)i; (void)j; (void)k; break;
    case 12: vb(P1); break;
    case 13: text_init_charset(vb(P1)); break;
    case 14: get_word_vararg(table); text_charset_colors(table); break;
    default: FATAL("cursorCommand: subop %d", g.opcode & 0x1F);
    }
    g.vars[VAR_CURSORSTATE] = g.cursor_state;
    g.vars[VAR_USERPUT] = g.userput;
}

/* ------------------------------------------------------------------ resources, sound, misc */
static void op_resourceRoutines(void) {
    int res = 0, op;
    g.opcode = fetch_byte();
    if (g.opcode != 17) res = vb(P1);
    op = g.opcode & 0x3F;
    switch (op) {
    case 1: res_script(res); break;                 /* load script */
    case 3: res_costume(res); break;                /* load costume */
    case 18: res_charset(res); break;               /* load charset */
    case 20: vw(P2); break;                         /* load object (flobject): TODO */
    default: break;                                 /* sound/room loading, nuke, lock, unlock: no-ops */
    }
}

static void op_startSound(void) { int s = vb(P1); g.vars[VAR_LAST_SOUND] = s; sound_start(s); }
static void op_stopSound(void) { sound_stop(vb(P1)); }
static void op_startMusic(void) { sound_start(vb(P1)); }
static void op_stopMusic(void) { sound_stop_all(); }
static void op_isSoundRunning(void) { int s; get_result_pos(); s = vb(P1); set_result(sound_running(s)); }
static void op_debug(void) { int a = vw(P1); LOG("script debug: %d", a); }
static void op_systemOps(void) {
    int s = fetch_byte();
    if (s == 3) g.quit = 1;
    else LOG("systemOps %d", s);
}
static void op_saveLoadGame(void) { get_result_pos(); vb(P1); set_result(0); }
static void op_saveLoadVars(void) {
    int mode = fetch_byte();
    (void)mode;
    while ((g.opcode = fetch_byte()) != 0) {
        switch (g.opcode & 0x1F) {
        case 1: get_result_pos(); get_result_pos(); break;
        case 2: vb(P1); vb(P2); break;
        case 3: g.pc += res_str_len(g.pc) + 1; break;
        case 4: return;
        case 0x1F: return;
        default: FATAL("saveLoadVars subop %d", g.opcode & 0x1F);
        }
    }
}
