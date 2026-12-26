/* ScarmmVM: a SCUMM v4 interpreter for Monkey Island 1 (Amiga data) on the Acorn A3020.
 *
 * Behaviour follows ScummVM's engines/scumm (GPL), from which this is derived.
 * Engine state lives in one global struct `g`; modules: res, vm, object, room, gfx,
 * actor, costume, text, verb, box, input.
 */
#ifndef SCUMM_H
#define SCUMM_H

#include "types.h"
#include "util.h"
#include "plat.h"

/* ------------------------------------------------------------------ limits (ScummVM v4 values) */
#define NUM_VARS           800
#define NUM_BITVARS        4096
#define NUM_GLOBAL_OBJECTS 1000
#define NUM_LOCAL_OBJECTS  200
#define NUM_SCRIPT_SLOT    40
#define NUM_SCRIPT_LOCAL   25
#define NUM_NEST           15
#define NUM_SENTENCE       6
#define NUM_ACTORS         13
#define NUM_VERBS          100
#define NUM_INVENTORY      80
#define NUM_STRINGS        50
#define NUM_CUTSCENE       5
#define NUM_ROOMS          100
#define NUM_SCRIPTS        200
#define NUM_COSTUMES       200
#define NUM_SOUNDS         200
#define NUM_CHARSETS       5
#define NUM_NEWNAMES       50
#define VM_STACK           150

#define SCREEN_W 320
#define SCREEN_H 200

/* ------------------------------------------------------------------ well-known variables (v4) */
enum {
    VAR_KEYPRESS = 0, VAR_EGO = 1, VAR_CAMERA_POS_X = 2, VAR_HAVE_MSG = 3, VAR_ROOM = 4,
    VAR_OVERRIDE = 5, VAR_MACHINE_SPEED = 6, VAR_ME = 7, VAR_NUM_ACTOR = 8, VAR_CURRENT_LIGHTS = 9, VAR_CURRENTDRIVE = 10,
    VAR_TMR_1 = 11, VAR_TMR_2 = 12, VAR_TMR_3 = 13, VAR_MUSIC_TIMER = 14,
    VAR_ACTOR_RANGE_MIN = 15, VAR_ACTOR_RANGE_MAX = 16, VAR_CAMERA_MIN_X = 17, VAR_CAMERA_MAX_X = 18,
    VAR_TIMER_NEXT = 19, VAR_VIRT_MOUSE_X = 20, VAR_VIRT_MOUSE_Y = 21, VAR_ROOM_RESOURCE = 22,
    VAR_LAST_SOUND = 23, VAR_CUTSCENEEXIT_KEY = 24, VAR_TALK_ACTOR = 25, VAR_CAMERA_FAST_X = 26,
    VAR_SCROLL_SCRIPT = 27, VAR_ENTRY_SCRIPT = 28, VAR_ENTRY_SCRIPT2 = 29, VAR_EXIT_SCRIPT = 30,
    VAR_EXIT_SCRIPT2 = 31, VAR_VERB_SCRIPT = 32, VAR_SENTENCE_SCRIPT = 33, VAR_INVENTORY_SCRIPT = 34,
    VAR_CUTSCENE_START_SCRIPT = 35, VAR_CUTSCENE_END_SCRIPT = 36, VAR_CHARINC = 37,
    VAR_WALKTO_OBJ = 38, VAR_DEBUGMODE = 39, VAR_HEAPSPACE = 40, VAR_RESTART_KEY = 42,
    VAR_PAUSE_KEY = 43, VAR_MOUSE_X = 44, VAR_MOUSE_Y = 45, VAR_TIMER = 46, VAR_TIMER_TOTAL = 47,
    VAR_SOUNDCARD = 48, VAR_VIDEOMODE = 49, VAR_MAINMENU_KEY = 50, VAR_FIXEDDISK = 51,
    VAR_CURSORSTATE = 52, VAR_USERPUT = 53, VAR_SOUNDRESULT = 56, VAR_TALKSTOP_KEY = 57,
    VAR_FADE_DELAY = 59, VAR_SOUNDPARAM = 64, VAR_SOUNDPARAM2 = 65, VAR_SOUNDPARAM3 = 66,
    VAR_INPUTMODE = 67, VAR_MEMORY_PERFORMANCE = 68, VAR_VIDEO_PERFORMANCE = 69
};

/* where a script's code lives */
enum { WIO_NOT_FOUND = -1, WIO_INVENTORY = 0, WIO_ROOM = 1, WIO_GLOBAL = 2, WIO_LOCAL = 3, WIO_FLOBJECT = 4 };
enum { ss_dead = 0, ss_paused = 1, ss_running = 2 };

/* script numbers used for room entry/exit code (ScummVM kScriptNumENCD/EXCD) */
#define SCRIPT_ENCD 10002
#define SCRIPT_EXCD 10001

typedef struct {
    u16 number;
    u32 offs;              /* offset of the program counter from the code base */
    s32 delay;
    u8  status, where, freezeResistant, recursive, freezeCount, didexec, cutsceneOverride;
} ScriptSlot;

typedef struct { u16 number; u8 where, slot; } NestedScript;

typedef struct { u8 verb, preposition; u16 objectA, objectB; u8 freezeCount; } Sentence;

/* ------------------------------------------------------------------ objects */
typedef struct {
    u16 id;
    s16 x, y, width, height;    /* pixels */
    s16 walk_x, walk_y;
    u8  parent, parentstate, dir, state;
    u32 oc;                     /* offset of the OC block in the room buffer */
    u32 oi;                     /* offset of the OI block in the room buffer, 0 = none */
} Object;

/* ------------------------------------------------------------------ actors */
typedef struct {
    u16 curpos[16], start[16], end[16], frame[16];
    u16 stopped;
    u8  animCounter;
} CostumeState;

typedef struct {
    s16 x, y, elevation;
    s16 width, top, bottom;
    s16 walkdest_x, walkdest_y, walkbox_dest;
    s16 cur_box;                /* walkbox */
    u16 costume, facing, targetFacing;
    u8  room, visible, moving, needRedraw, ignoreBoxes, forceClip, talkColor, frame, costumeNeedsInit;
    s16 draw_left, draw_right;  /* screen-space x extent of the last drawn frame (room coords) */
    u8  initFrame, walkFrame, standFrame, talkStartFrame, talkStopFrame;
    u8  speedx, speedy, animSpeed, animProgress, scalex, scaley;
    u8  palette[32];
    u16 sound;
    char name[32];
    CostumeState cost;
    /* walking (ScummVM Actor::walkData) */
    s32 walk_xfrac, walk_yfrac, walk_deltaXFactor, walk_deltaYFactor;
    s16 walk_cur_x, walk_cur_y, walk_next_x, walk_next_y, walk_curbox, walk_nextbox;
    u8  walk_point3valid;
    s16 walk_point3x, walk_point3y;
} Actor;

/* ------------------------------------------------------------------ verbs */
typedef struct {
    u16 verbid;
    s16 x, y, x2, y2;           /* rect */
    u8  color, hicolor, dimcolor, bkcolor, type, curmode, saveid, key, center, charset;
    u16 imgindex;
    u8  name[64];
} Verb;

/* ------------------------------------------------------------------ text */
typedef struct {
    s16 xpos, ypos, right, height;
    u8  color, center, overhead, charset;
    s16 t_xpos, t_ypos, t_right;
    u8  t_color, t_center, t_overhead, t_charset;
} StringTab;

/* ------------------------------------------------------------------ engine */
typedef struct {
    /* index */
    u8  room_disk[NUM_ROOMS];
    u8  script_room[NUM_SCRIPTS]; u32 script_offs[NUM_SCRIPTS]; int num_scripts;
    u8  sound_room[NUM_SOUNDS];   u32 sound_offs[NUM_SOUNDS];   int num_sounds;
    u8  costume_room[NUM_COSTUMES]; u32 costume_offs[NUM_COSTUMES]; int num_costumes;
    u32 class_data[NUM_GLOBAL_OBJECTS];
    u8  owner[NUM_GLOBAL_OBJECTS], state[NUM_GLOBAL_OBJECTS];

    /* loaded resources */
    u8 *scripts[NUM_SCRIPTS];            /* SC blocks (6-byte header) */
    u8 *costumes[NUM_COSTUMES];          /* CO blocks */
    u8 *charsets[NUM_CHARSETS];
    u8 *strings[NUM_STRINGS];
    u8  palettes[NUM_ROOMS][80];         /* VIDC regs + SCUMM colour -> pixel byte */

    /* current room */
    int room, room_resource;             /* room is the script-visible number, may be a pseudo room */
    u8 *room_data;                       /* whole rNNN file: LF header, RO at offset 8 */
    int room_size;
    int room_width, room_height, num_objects_in_room;
    u32 encd_offs, excd_offs;            /* offsets of EN/EX code (from room_data) */
    u32 local_script_offs[256];          /* local script code offsets, by number - 200 */
    Object objs[NUM_LOCAL_OBJECTS];      /* slot 0 unused */
    u8 *room_pixels;                     /* decoded background, room_width x room_height, SCUMM colours */
    u8 *room_mask;                       /* z-plane 1, 1 bit per pixel (later) */

    /* VM */
    s16 vars[NUM_VARS];
    u8  bitvars[NUM_BITVARS / 8];
    s16 localvar[NUM_SCRIPT_SLOT][NUM_SCRIPT_LOCAL];
    ScriptSlot slot[NUM_SCRIPT_SLOT];
    NestedScript nest[NUM_NEST];
    int num_nested;
    int cur;                             /* current slot, 0xFF = none */
    u8  ego_positioned;                  /* an entry script put the ego somewhere (loadRoomWithEgo) */
    const u8 *code;                      /* base of the current script's code */
    const u8 *pc;
    u8  opcode;
    int result_var;
    s16 stack[VM_STACK]; int sp;
    Sentence sentence[NUM_SENTENCE]; int sentence_num;
    /* cutscenes */
    int cutscene_sp;
    u8  cutscene_script[NUM_CUTSCENE];
    u32 cutscene_ptr[NUM_CUTSCENE];
    s16 cutscene_data[NUM_CUTSCENE];
    int cutscene_script_index;

    /* inventory */
    u16 inventory[NUM_INVENTORY];
    u8 *inventory_code[NUM_INVENTORY];   /* copied OC blocks */
    u16 newname_obj[NUM_NEWNAMES];
    u8 *newname[NUM_NEWNAMES];

    /* actors, verbs, text */
    Actor actors[NUM_ACTORS];
    Verb verbs[NUM_VERBS];
    StringTab string[6];
    int talk_delay, have_msg_pending, actor_to_print_for;
    u8  msg_buf[512];

    /* camera and screen */
    int camera_x, camera_dest_x, camera_last_x, camera_mode, camera_follows, camera_moving;
    int screen_top, screen_height;       /* main room area (setScreen) */
    int full_redraw;
    u8  room_palette_map[32];            /* SCUMM colour -> pixel byte for the current room */
    u8  shadow[32];                      /* roomOps setPalColor: colour c is shown as shadow[c] */
    int shadow_active;                   /* shadow is not the identity */
    int switch_effect, switch_effect2;   /* oldRoomEffect: fade-in / fade-out effect for room changes */
    int new_effect, do_effect, screen_effect_flag;
    u8  fb[SCREEN_W * SCREEN_H] __attribute__((aligned(4)));

    /* input */
    int mouse_x, mouse_y, buttons, last_buttons, key, cursor_state, userput;
    int clicked;

    int quit;
    int copy_protection;
    int dump_on_exit;                    /* debug: list scripts/actors when quitting */                 /* run the code-wheel quiz (off by default, as in ScummVM) */
    int frame;
    u32 trace;                           /* debug: trace opcodes */
} Engine;

extern Engine g;
/* pseudoRoom: pseudo room (0x80 | n) -> real room. Kept outside Engine so saves from before it
 * existed still load; saved as an optional trailing section. */
extern u8 resource_mapper[128];
extern int scumm_boot_param;            /* start-up jump code for the boot script, 0 = normal */

int  scumm_str_len(const u8 *s);       /* escape-aware length of a script string (ops.c) */

/* res.c */
void res_init(void);
void res_room_path(char *buf, int room);
u8  *res_load_room_file(int room, int *size);
u8  *res_script(int n);
u8  *res_costume(int n);
u8  *res_charset(int n);
const u8 *find_block(const u8 *start, const u8 *end, const char *tag);

/* vm.c */
void vm_init(void);
int  read_var(u32 var);
void write_var(u32 var, int value);
void run_script(int script, int freezeResistant, int recursive, const s16 *args);
void run_object_script(int object, int entry, int freezeResistant, int recursive, const s16 *args);
void stop_script(int script);
void stop_object_script(int script);
void run_all_scripts(void);
void decrease_script_delay(int amount);
void freeze_scripts(int flag);
void unfreeze_scripts(void);
int  is_script_running(int script);
void run_entry_script(void);
void run_exit_script(void);
void kill_scripts_and_resources(void);
void check_and_run_sentence_script(void);
void do_sentence(int verb, int objA, int objB);
void run_input_script(int area, int val, int mode);
void execute_script(void);
void update_script_ptr(void);
void get_script_base(void);

/* object.c */
int  get_owner(int obj);
void put_owner(int obj, int owner);
int  get_state(int obj);
void put_state(int obj, int state);
int  get_class(int obj, int cls);
void put_class(int obj, int cls, int set);
int  get_object_index(int obj);
int  where_is_object(int obj);
const u8 *get_obcd(int obj);         /* OC block of a room or inventory object */
int  get_verb_entrypoint(int obj, int entry);
void reset_room_objects(void);
void update_object_states(void);
const u8 *get_obj_or_actor_name(int obj);
int  get_inventory_count(int owner);
int  find_inventory(int owner, int idx);
void add_object_to_inventory(int obj, int room);
int  get_obj_x(int obj), get_obj_y(int obj);
int  get_object_xy_pos(int obj, int *x, int *y, int *dir);
int  find_object(int x, int y);
void set_object_name(int obj, const u8 *name);
void draw_object(int i);

/* room.c */
void start_scene(int room);
void set_camera_at(int x);
void camera_set_at_ex(int x);
void camera_pan_to(int x);
void set_camera_follows(Actor *a);
void actor_follow_camera(int act);
void move_camera(void);
void init_screens(int top, int bottom);
void room_reload(void);

/* gfx.c */
void gfx_decode_room(void);
void gfx_draw_frame(void);
/* effects.c: room transitions (ScummVM fadeIn/fadeOut/transitionEffect) and the shadow palette */
void scumm_present(u8 *buf);
void fx_fade_in(int effect);
void fx_fade_out(int effect);
void fx_set_shadow(int from, int to);
void fx_reset_shadow(void);
const u8 *gfx_actor_mask(Actor *a, int *pitch);

/* actor.c */
void actors_init(void);
Actor *deref_actor(int a);
void actor_put(Actor *a, int x, int y, int room);
void actor_show(Actor *a);
void actor_hide(Actor *a);
void actor_animate(Actor *a, int anim);
void actor_start_walk(Actor *a, int x, int y, int dir);
void actor_set_direction(Actor *a, int dir);
void actor_turn_to(Actor *a, int dir);
void actor_set_costume(Actor *a, int c);
void actors_walk(void);
void actor_adjust_xy(Actor *a, int *x, int *y);
void actors_animate(void);
void actors_draw(void);
void actor_init(Actor *a, int mode);
int  actor_from_pos(int x, int y);
int  old_dir_to_new(int d);
int  new_dir_to_old(int d);
void costume_decode_data(Actor *a, int frame, u32 usemask);
void costume_draw(Actor *a);
void stop_talk(void);

/* text.c */
void text_init(void);
void text_clear_strings(void);
void text_fill_rect(int x, int y, int x2, int y2, int color);
int  text_draw_verb(u8 *layer, int x, int y, const u8 *s, int color, int charset);
int  text_font_height(void);
int  text_have_msg(void);
void text_convert_message(const u8 *src, u8 *dst, int size);
const u8 *text_current_msg(int *actor);  /* converted message text and talking actor (probe) */
void scumm_main(void);
void scumm_dump_state(void);            /* debugging: engine state through plat_log */
extern int scumm_trace_input;           /* debugging: log clicks and the ego's walks */
void actor_animate_frame(Actor *a, int f);
void text_print_string(int slot, const u8 *msg);
void text_init_charset(int n);
void text_charset_colors(const s16 *table);
void text_update(void);
void text_draw(void);
int  text_string_width(const u8 *s);

/* verb.c */
int  verb_slot(int id, int saveid);
void verb_kill(int slot);
void verb_set_name(int slot, const u8 *s);
const u8 *verb_name(int slot);
extern u8 *verb_long_name[NUM_VERBS];
void verb_set_object(int room, int obj, int slot);
void verb_draw(int slot, int mode);
void verbs_draw(void);
void check_exec_verbs(void);

/* profiling: per-phase milliseconds accumulated by scumm_loop (shown by the RISC OS front end) */
enum { PROF_INPUT, PROF_SCRIPTS, PROF_WALK, PROF_ROOM, PROF_ACTORS, PROF_TEXT, PROF_PRESENT, PROF_N };
extern u32 prof_ms[PROF_N];

/* save.c */
int  save_game(int slot);
int  load_game(int slot);
void save_menu(void);
void box_save_state(u8 **wp);
void box_load_state(const u8 **rp, const u8 *end);
void sound_save_state(u8 **wp);
void sound_load_state(const u8 **rp, const u8 *end);
void text_reset(void);

/* sound.c */
void sound_init(void);
void sound_start(int nr);
void sound_stop(int nr);
void sound_stop_all(void);
int  sound_running(int nr);
void sound_update(void);

/* box.c */
void box_init_room(void);
void box_set_flags(int box, int flags);
void box_set_scale(int box, int scale);
void box_create_matrix(void);
int  box_check_xy(int box, int x, int y);

/* more actor/object helpers */
void actor_walk_to_actor(int a, int b, int dist);
void actor_face_object(Actor *a, int obj);
int  get_obj_act_dist(int a, int b);
void gfx_draw_box(int x, int y, int x2, int y2, int color);
void abort_cutscene(void);

#endif
