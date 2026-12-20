/* Script scheduler and variables (ScummVM engines/scumm/script.cpp, v4 behaviour). */
#include "scumm.h"

void vm_init(void) {
    memset(g.slot, 0, sizeof g.slot);
    g.cur = 0xFF;
    g.num_nested = 0;
    g.cutscene_script_index = 0xFF;
}

/* ------------------------------------------------------------------ variables */
int read_var(u32 var) {
    if (var & 0x2000) {
        int a = rd16(g.pc); g.pc += 2;
        if (a & 0x2000) var += read_var(a & ~0x2000);
        else var += a & 0xFFF;
        var &= ~0x2000;
    }
    if (!(var & 0xF000)) {
        if (var >= NUM_VARS) FATAL("read_var: var %d", var);
        return g.vars[var];
    }
    if (var & 0x8000) {
        var &= 0x7FFF;
        if (var >= NUM_BITVARS) FATAL("read_var: bitvar %d", var);
        return (g.bitvars[var >> 3] >> (var & 7)) & 1;
    }
    if (var & 0x4000) {
        var &= 0xFFF;
        if (var >= NUM_SCRIPT_LOCAL || g.cur == 0xFF) FATAL("read_var: local %d", var);
        return g.localvar[g.cur][var];
    }
    FATAL("read_var: bad var %x", var);
    return 0;
}

void write_var(u32 var, int value) {
    if (!(var & 0xF000)) {
        if (var >= NUM_VARS) FATAL("write_var: var %d", var);
        g.vars[var] = value;
        return;
    }
    if (var & 0x8000) {
        var &= 0x7FFF;
        if (var >= NUM_BITVARS) FATAL("write_var: bitvar %d", var);
        if (value) g.bitvars[var >> 3] |= 1 << (var & 7);
        else g.bitvars[var >> 3] &= ~(1 << (var & 7));
        return;
    }
    if (var & 0x4000) {
        var &= 0xFFF;
        if (var >= NUM_SCRIPT_LOCAL || g.cur == 0xFF) FATAL("write_var: local %d", var);
        g.localvar[g.cur][var] = value;
        return;
    }
    FATAL("write_var: bad var %x", var);
}

/* ------------------------------------------------------------------ script slots */
static void init_locals(int slot, const s16 *args) {
    int i;
    for (i = 0; i < NUM_SCRIPT_LOCAL; i++) g.localvar[slot][i] = args ? args[i] : 0;
}

static int get_script_slot(void) {
    int i;
    for (i = 1; i < NUM_SCRIPT_SLOT; i++)
        if (g.slot[i].status == ss_dead) return i;
    FATAL("too many scripts running");
    return -1;
}

void update_script_ptr(void) {
    if (g.cur == 0xFF) return;
    g.slot[g.cur].offs = g.pc - g.code;
}

/* Set g.code to the base the current slot's offset is relative to. */
void get_script_base(void) {
    ScriptSlot *s;
    int i;
    if (g.cur == 0xFF) return;
    s = &g.slot[g.cur];
    switch (s->where) {
    case WIO_INVENTORY:
        for (i = 0; i < NUM_INVENTORY; i++)
            if (g.inventory[i] == s->number) break;
        if (i == NUM_INVENTORY) FATAL("inventory script %d not found", s->number);
        g.code = g.inventory_code[i];
        break;
    case WIO_LOCAL:
    case WIO_ROOM:
        g.code = g.room_data;
        break;
    case WIO_GLOBAL:
        g.code = res_script(s->number);
        break;
    default:
        FATAL("bad script location %d", s->where);
    }
}

static void reset_script_ptr(void) {
    if (g.cur == 0xFF) return;
    g.pc = g.code + g.slot[g.cur].offs;
}

static void run_script_nested(int script) {
    NestedScript *nest;
    update_script_ptr();
    if (g.num_nested >= NUM_NEST) FATAL("too many nested scripts");
    nest = &g.nest[g.num_nested];
    if (g.cur == 0xFF) {
        nest->number = 0;
        nest->where = 0xFF;
    } else {
        nest->number = g.slot[g.cur].number;
        nest->where = g.slot[g.cur].where;
        nest->slot = g.cur;
    }
    g.num_nested++;
    g.cur = script;
    get_script_base();
    reset_script_ptr();
    execute_script();
    if (g.num_nested) g.num_nested--;
    if (nest->number) {
        ScriptSlot *s = &g.slot[nest->slot];
        if (s->number == nest->number && s->where == nest->where &&
            s->status != ss_dead && s->freezeCount == 0) {
            g.cur = nest->slot;
            get_script_base();
            reset_script_ptr();
            return;
        }
    }
    g.cur = 0xFF;
}

static void start_slot(int slot, int number, u32 offs, int where, int freezeResistant, int recursive, const s16 *args) {
    ScriptSlot *s = &g.slot[slot];
    s->number = number;
    s->offs = offs;
    s->status = ss_running;
    s->where = where;
    s->freezeResistant = freezeResistant;
    s->recursive = recursive;
    s->freezeCount = 0;
    s->delay = 0;
    s->cutsceneOverride = 0;
    init_locals(slot, args);
    run_script_nested(slot);
}

void run_script(int script, int freezeResistant, int recursive, const s16 *args) {
    u32 offs;
    int where;
    if (!script) return;
    if (!recursive) stop_script(script);
    if (script < g.num_scripts) {
        res_script(script);
        offs = 6;                                   /* skip the SC header */
        where = WIO_GLOBAL;
    } else {
        int n = script - 200;
        if (n < 0 || n > 255 || !g.local_script_offs[n])
            FATAL("local script %d is not in room %d", script, g.room);
        offs = g.local_script_offs[n];
        where = WIO_LOCAL;
    }
    if (g.trace) LOG("runScript %d", script);
    start_slot(get_script_slot(), script, offs, where, freezeResistant, recursive, args);
}

void run_object_script(int object, int entry, int freezeResistant, int recursive, const s16 *args) {
    int where, offs;
    const u8 *oc;
    if (!object) return;
    if (!recursive) stop_object_script(object);
    where = where_is_object(object);
    if (where == WIO_NOT_FOUND) {
        LOG("code for object %d not in room %d", object, g.room);
        return;
    }
    offs = get_verb_entrypoint(object, entry);
    if (!offs) return;
    oc = get_obcd(object);
    if (where == WIO_INVENTORY) {
        /* inventory code is a private copy: offsets are relative to the copy */
        start_slot(get_script_slot(), object, offs, WIO_INVENTORY, freezeResistant, recursive, args);
    } else {
        start_slot(get_script_slot(), object, (oc - g.room_data) + offs, WIO_ROOM, freezeResistant, recursive, args);
    }
}

void stop_script(int script) {
    int i;
    if (!script) return;
    for (i = 0; i < NUM_SCRIPT_SLOT; i++) {
        ScriptSlot *s = &g.slot[i];
        if (script == s->number && s->status != ss_dead && (s->where == WIO_GLOBAL || s->where == WIO_LOCAL)) {
            s->number = 0;
            s->status = ss_dead;
            if (g.cur == i) g.cur = 0xFF;
        }
    }
    for (i = 0; i < g.num_nested; i++) {
        if (g.nest[i].number == script && (g.nest[i].where == WIO_GLOBAL || g.nest[i].where == WIO_LOCAL)) {
            g.nest[i].number = 0;
            g.nest[i].slot = 0xFF;
            g.nest[i].where = 0xFF;
        }
    }
}

void stop_object_script(int script) {
    int i;
    if (!script) return;
    for (i = 0; i < NUM_SCRIPT_SLOT; i++) {
        ScriptSlot *s = &g.slot[i];
        if (script == s->number && s->status != ss_dead &&
            (s->where == WIO_ROOM || s->where == WIO_INVENTORY || s->where == WIO_FLOBJECT)) {
            s->number = 0;
            s->status = ss_dead;
            if (g.cur == i) g.cur = 0xFF;
        }
    }
    for (i = 0; i < g.num_nested; i++) {
        if (g.nest[i].number == script &&
            (g.nest[i].where == WIO_ROOM || g.nest[i].where == WIO_INVENTORY || g.nest[i].where == WIO_FLOBJECT)) {
            g.nest[i].number = 0;
            g.nest[i].slot = 0xFF;
            g.nest[i].where = 0xFF;
        }
    }
}

int is_script_running(int script) {
    int i;
    for (i = 0; i < NUM_SCRIPT_SLOT; i++)
        if (g.slot[i].number == script && (g.slot[i].where == WIO_GLOBAL || g.slot[i].where == WIO_LOCAL) &&
            g.slot[i].status != ss_dead)
            return 1;
    return 0;
}

static int is_script_in_use(int script) {
    int i;
    for (i = 0; i < NUM_SCRIPT_SLOT; i++)
        if (g.slot[i].number == script) return 1;
    return 0;
}

void freeze_scripts(int flag) {
    int i;
    for (i = 0; i < NUM_SCRIPT_SLOT; i++) {
        if (g.cur != i && g.slot[i].status != ss_dead && (!g.slot[i].freezeResistant || flag >= 0x80)) {
            g.slot[i].status |= 0x80;
            g.slot[i].freezeCount++;
        }
    }
    for (i = 0; i < NUM_SENTENCE; i++) g.sentence[i].freezeCount++;
    if (g.cutscene_script_index != 0xFF) {
        g.slot[g.cutscene_script_index].status &= 0x7F;
        g.slot[g.cutscene_script_index].freezeCount = 0;
    }
}

void unfreeze_scripts(void) {
    int i;
    for (i = 0; i < NUM_SCRIPT_SLOT; i++)
        if (g.slot[i].status & 0x80)
            if (!--g.slot[i].freezeCount) g.slot[i].status &= 0x7F;
    for (i = 0; i < NUM_SENTENCE; i++)
        if (g.sentence[i].freezeCount > 0) g.sentence[i].freezeCount--;
}

void run_all_scripts(void) {
    int i;
    for (i = 0; i < NUM_SCRIPT_SLOT; i++) g.slot[i].didexec = 0;
    g.cur = 0xFF;
    for (i = 0; i < NUM_SCRIPT_SLOT; i++) {
        if (g.slot[i].status == ss_running && !g.slot[i].didexec) {
            g.cur = i;
            get_script_base();
            reset_script_ptr();
            execute_script();
        }
    }
}

void decrease_script_delay(int amount) {
    int i;
    for (i = 0; i < NUM_SCRIPT_SLOT; i++) {
        ScriptSlot *s = &g.slot[i];
        if (s->status == ss_paused) {
            s->delay -= amount;
            if (s->delay < 0) {
                s->status = ss_running;
                s->delay = 0;
            }
        }
    }
}

static void run_room_code(int number, u32 offs) {
    int slot = get_script_slot();
    start_slot(slot, number, offs, WIO_ROOM, 0, 0, 0);
}

void run_exit_script(void) {
    if (g.vars[VAR_EXIT_SCRIPT]) run_script(g.vars[VAR_EXIT_SCRIPT], 0, 0, 0);
    if (g.excd_offs) run_room_code(SCRIPT_EXCD, g.excd_offs);
    if (g.vars[VAR_EXIT_SCRIPT2]) run_script(g.vars[VAR_EXIT_SCRIPT2], 0, 0, 0);
}

void run_entry_script(void) {
    if (g.vars[VAR_ENTRY_SCRIPT]) run_script(g.vars[VAR_ENTRY_SCRIPT], 0, 0, 0);
    if (g.encd_offs) run_room_code(SCRIPT_ENCD, g.encd_offs);
    if (g.vars[VAR_ENTRY_SCRIPT2]) run_script(g.vars[VAR_ENTRY_SCRIPT2], 0, 0, 0);
}

void kill_scripts_and_resources(void) {
    int i;
    for (i = 0; i < NUM_SCRIPT_SLOT; i++) {
        ScriptSlot *s = &g.slot[i];
        if (s->where == WIO_ROOM || s->where == WIO_FLOBJECT || s->where == WIO_LOCAL) {
            s->cutsceneOverride = 0;
            s->status = ss_dead;
        }
    }
    /* drop new names of objects that no longer belong to anyone */
    for (i = 0; i < NUM_NEWNAMES; i++) {
        int obj = g.newname_obj[i];
        if (obj) {
            int owner = get_owner(obj);
            if (owner == 0 || owner == 15) {
                g.newname_obj[i] = 0;
                plat_free(g.newname[i]);
                g.newname[i] = 0;
            }
        }
    }
}

/* ------------------------------------------------------------------ sentences and input */
void do_sentence(int verb, int objA, int objB) {
    Sentence *st;
    if (g.sentence_num >= NUM_SENTENCE) FATAL("sentence queue full");
    st = &g.sentence[g.sentence_num++];
    st->verb = verb;
    st->objectA = objA;
    st->objectB = objB;
    st->preposition = objB != 0;
    st->freezeCount = 0;
}

void check_and_run_sentence_script(void) {
    int i, script = g.vars[VAR_SENTENCE_SCRIPT];
    s16 args[NUM_SCRIPT_LOCAL];
    Sentence *st;
    memset(args, 0, sizeof args);
    if (is_script_in_use(script))
        for (i = 0; i < NUM_SCRIPT_SLOT; i++)
            if (g.slot[i].number == script && g.slot[i].status != ss_dead && g.slot[i].freezeCount == 0)
                return;
    if (!g.sentence_num || g.sentence[g.sentence_num - 1].freezeCount) return;
    g.sentence_num--;
    st = &g.sentence[g.sentence_num];
    if (st->preposition && st->objectB == st->objectA) return;
    args[0] = st->verb;
    args[1] = st->objectA;
    args[2] = st->objectB;
    g.cur = 0xFF;
    if (script) run_script(script, 0, 0, args);
}

void run_input_script(int area, int val, int mode) {
    s16 args[NUM_SCRIPT_LOCAL];
    memset(args, 0, sizeof args);
    args[0] = area;
    args[1] = val;
    args[2] = mode;
    if (g.vars[VAR_VERB_SCRIPT]) run_script(g.vars[VAR_VERB_SCRIPT], 0, 0, args);
}
