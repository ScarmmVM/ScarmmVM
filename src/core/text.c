/* Text: charsets, talking, system strings (ScummVM string.cpp / charset.cpp, v4 paths).
 * Text is drawn into an overlay (`text_layer`, SCUMM colours, 0xFF = transparent) composed
 * over the frame; "talk" text is removed by stop_talk, drawString text by text_clear_strings. */
#include "scumm.h"

#define VAR_V5_TALK_STRING_Y 54

static u8 talk_layer[SCREEN_W * SCREEN_H] __attribute__((aligned(4)));     /* actor speech */
static u8 string_layer[SCREEN_W * SCREEN_H] __attribute__((aligned(4)));   /* drawString (slot 1) output */
/* rows [top, bottom) of each layer that may hold pixels (so drawing/clearing skips empty rows) */
static int talk_top = SCREEN_H, talk_bottom = 0, string_top = SCREEN_H, string_bottom = 0;
static const u8 *draw_map;                      /* non-null: write map[colour] (direct to the frame) */

static void mark_rows(u8 *layer, int y0, int y1) {
    if (y0 < 0) y0 = 0;
    if (y1 > SCREEN_H) y1 = SCREEN_H;
    if (layer == talk_layer) {
        if (y0 < talk_top) talk_top = y0;
        if (y1 > talk_bottom) talk_bottom = y1;
    } else if (layer == string_layer) {
        if (y0 < string_top) string_top = y0;
        if (y1 > string_bottom) string_bottom = y1;
    }
}
static u8 charset_color_map[16];
static u8 charset_data[NUM_CHARSETS][16];
static int cur_charset;
static const u8 *font;                          /* charset data + 17 (v4) */
static int font_bpp, font_height;
static int text_color;

u8 text_watch_msg[512];                          /* converted message (read by watch.c's readers) */
int text_watch_actor = 0xFF;                     /* the actor talking */
#define msg text_watch_msg
#define talking_actor text_watch_actor
static int msg_pos, keep_text, have_msg, charset_color;
static int next_left, next_top, start_left;
static int use_talk_anims;

void text_init(void) {
    memset(talk_layer, 0xFF, sizeof talk_layer);
    memset(string_layer, 0xFF, sizeof string_layer);
    talk_top = string_top = SCREEN_H;
    talk_bottom = string_bottom = 0;
}

/* ------------------------------------------------------------------ charsets */
static void set_cur_id(int id) {
    if (id < 1 || id >= NUM_CHARSETS) return;
    cur_charset = id;
    font = res_charset(id) + 4 + 17;            /* resource = file minus its 4-byte size */
    font_bpp = font[0];
    font_height = font[1];
}

void text_init_charset(int n) {
    int i;
    g.string[0].t_charset = n;
    g.string[1].t_charset = n;
    for (i = 0; i < 16; i++) charset_color_map[i] = charset_data[n < NUM_CHARSETS ? n : 0][i];
    set_cur_id(n);
}

void text_charset_colors(const s16 *table) {
    int i, cs = g.string[1].t_charset;
    for (i = 0; i < 16; i++)
        charset_color_map[i] = charset_data[cs < NUM_CHARSETS ? cs : 0][i] = (u8)table[i];
}

static int char_width(int c) {
    u32 offs;
    if (!font || c == '@') return 0;                /* '@' pads names for later renaming: never drawn */
    offs = rd32(font + c * 4 + 4);
    if (!offs) return 0;
    return font[offs] + (s8)font[offs + 2];
}

/* ScummVM handleNextCharsetCode: in v4, 0xFE is an escape prefix just like 0xFF. */
#define IS_ESC(c) ((c) == 0xFF || (c) == 0xFE)

/* Width of text up to the end of the line. In verb text, code 8 also ends a line. */
static int verb_mode;
static int line_width(const u8 *s) {
    int w = 0, c;
    while ((c = *s++) != 0) {
        if (IS_ESC(c)) {
            c = *s++;
            if (c == 1 || c == 2 || c == 3 || (c == 8 && verb_mode)) break;
            if (c == 8) continue;
            if (c == 14) { set_cur_id(*s); s += 3; continue; }
            s += 2;
            continue;
        }
        if (c == 13) break;
        w += char_width(c);
    }
    return w;
}

int text_string_width(const u8 *s) {
    int save = cur_charset, w;
    w = line_width(s);
    set_cur_id(save);
    return w;
}

/* Draw one glyph into `layer` at (x, y) screen coordinates; returns the advance. */
static int draw_char(u8 *layer, int x, int y, int c, int first) {
    u32 offs;
    const u8 *p;
    int w, h, ox, oy, xx, yy, bits, numbits, color;
    if (!font || c == '@') return 0;
    offs = rd32(font + c * 4 + 4);
    if (!offs) return 0;
    p = font + offs;
    w = p[0]; h = p[1];
    ox = first ? 0 : (s8)p[2];
    oy = (s8)p[3];
    p += 4;
    x += ox;
    y += oy;
    if (layer) mark_rows(layer, y, y + h);
    charset_color_map[1] = text_color;
    bits = *p++;
    numbits = 8;
    for (yy = 0; yy < h; yy++) {
        for (xx = 0; xx < w; xx++) {
            color = (bits >> (8 - font_bpp)) & 0xFF;
            if (color && layer && x + xx >= 0 && x + xx < SCREEN_W && y + yy >= 0 && y + yy < SCREEN_H) {
                int v = charset_color_map[color];
                layer[(y + yy) * SCREEN_W + x + xx] = draw_map ? draw_map[v & 31] : v;
            }
            bits = (bits << font_bpp) & 0xFF;
            numbits -= font_bpp;
            if (numbits == 0) { bits = *p++; numbits = 8; }
        }
    }
    return w + ox;
}

/* ------------------------------------------------------------------ message conversion */
static int put_num(u8 *d, int v) {
    char tmp[12];
    int n = fmt(tmp, sizeof tmp, "%d", v), i;
    for (i = 0; i < n; i++) d[i] = tmp[i];
    return n;
}

static int put_str(u8 *d, const u8 *s, int max) {
    int n = 0;
    if (!s) return 0;
    while (s[n] && n < max) { d[n] = s[n]; n++; }
    return n;
}

void text_convert_message(const u8 *src, u8 *dst, int size);
#define convert_message text_convert_message
static int convert_depth;

/* ScummVM convertNameMessage/convertVerbMessage/convertStringMessage: the inserted text is
 * itself converted (an object name can contain a variable, e.g. "478 pieces of eight"). */
static int put_converted(u8 *d, const u8 *s, int room) {
    int n = 0;
    if (!s || room < 24) return 0;
    if (convert_depth >= 3) return put_str(d, s, room - 1);
    convert_depth++;
    text_convert_message(s, d, room);
    convert_depth--;
    while (d[n]) n++;
    return n;
}

void text_convert_message(const u8 *src, u8 *dst, int size) {
    u8 *d = dst, *end = dst + size - 16;
    int c, v, i;
    while ((c = *src++) != 0 && d < end) {
        if (c != 0xFF) { *d++ = c; continue; }
        c = *src++;
        if (c == 1 || c == 2 || c == 3 || c == 8) { *d++ = 0xFF; *d++ = c; continue; }
        v = rd16(src); src += 2;
        switch (c) {
        case 4: d += put_num(d, read_var(v)); break;
        case 5:                                     /* verb name */
            v = read_var(v);
            for (i = 1; i < NUM_VERBS; i++)
                if (g.verbs[i].verbid == v && g.verbs[i].saveid == 0) { d += put_converted(d, verb_name(i), end - d + 16); break; }
            break;
        case 6: d += put_converted(d, get_obj_or_actor_name(read_var(v)), end - d + 16); break;
        case 7:                                     /* string resource: the number itself in v4/v5 (ScummVM convertStringMessage reads a variable only in v3 and v6+) */
            if (v >= 0 && v < NUM_STRINGS) d += put_converted(d, g.strings[v], end - d + 16);
            break;
        default:                                    /* 9 anim, 10 sound, 12 colour, 13, 14 charset: keep */
            *d++ = 0xFF; *d++ = c; *d++ = v; *d++ = v >> 8;
        }
    }
    *d = 0;
}

/* ScummVM addLinebreaks: replace spaces with 13 so lines fit in maxwidth. */
static void add_linebreaks(u8 *s, int maxwidth) {
    int curw = 0, lastspace = -1, i = 0, c;
    if (maxwidth <= 0) return;
    while ((c = s[i]) != 0) {
        if (IS_ESC(c)) {
            c = s[i + 1];
            if (c == 1 || c == 3) { curw = 0; lastspace = -1; i += 2; continue; }
            if (c == 2 || c == 8) { i += 2; continue; }
            i += 4;
            continue;
        }
        if (c == ' ') lastspace = i;
        if (c == 13) { curw = 0; lastspace = -1; i++; continue; }
        curw += char_width(c);
        if (lastspace == -1) { i++; continue; }
        if (curw > maxwidth) {
            s[lastspace] = 13;
            curw = 0;
            i = lastspace + 1;
            lastspace = -1;
            continue;
        }
        i++;
    }
}

/* ------------------------------------------------------------------ talking */
static void restore_charset_bg(void) {
    /* ScummVM restoreCharsetBg: the text position starts again only here, so a message after
       one that ended in \keep carries on where it stopped (e.g. the pirates' "The three
       trials!" chorus, three lines in three colours). */
    next_left = g.string[0].xpos;
    next_top = g.string[0].ypos + g.screen_top;
    if (talk_bottom > talk_top)
        memset(talk_layer + talk_top * SCREEN_W, 0xFF, (talk_bottom - talk_top) * SCREEN_W);
    talk_top = SCREEN_H; talk_bottom = 0;
}

void stop_talk(void) {
    have_msg = 0;
    g.talk_delay = 0;
    if (talking_actor && talking_actor < 0x80) {
        Actor *a = &g.actors[talking_actor];
        if (a->room == g.room && use_talk_anims) {
            actor_animate_frame(a, a->talkStopFrame);
            use_talk_anims = 0;
        }
        talking_actor = 0xFF;
        g.vars[VAR_TALK_ACTOR] = 0xFF;
    }
    keep_text = 0;
    restore_charset_bg();
}

static void actor_talk(const u8 *m) {
    convert_message(m, msg, sizeof msg);
    if (g.actor_to_print_for == 0xFF) {
        if (!keep_text) stop_talk();
        talking_actor = 0xFF;
    } else {
        Actor *a = deref_actor(g.actor_to_print_for);
        if (a->room != g.room) return;
        if (!keep_text) stop_talk();
        talking_actor = a - g.actors;
    }
    g.vars[VAR_TALK_ACTOR] = talking_actor;
    if (talking_actor == 0xFF) charset_color = g.string[0].color;
    else charset_color = g.actors[talking_actor].talkColor;
    msg_pos = 0;
    g.talk_delay = 0;
    have_msg = 0xFF;
    g.vars[VAR_HAVE_MSG] = 0xFF;
    text_update();
}

static int new_line(int center, int xpos) {
    next_top += font_height;
    if (center) next_left = xpos - line_width(msg + msg_pos) / 2;
    else next_left = start_left;
    if (next_left < 0) next_left = 0;
    return 1;
}

/* ScummVM displayDialog (CHARSET_1): called each frame and after actorTalk. */
void text_update(void) {
    Actor *a = 0;
    StringTab *st = &g.string[0];
    int c, center, xpos, maxwidth;
    if (!have_msg) return;
    if (g.camera_dest_x / 8 != g.camera_x / 8 || g.camera_x != g.camera_last_x) return;
    if (talking_actor != 0xFF) a = &g.actors[talking_actor];
    if (a && st->overhead) {
        st->xpos = a->x - (g.camera_x - SCREEN_W / 2);
        if (g.vars[VAR_V5_TALK_STRING_Y] < 0)
            st->ypos = g.vars[VAR_V5_TALK_STRING_Y] + a->y + a->elevation;
        else
            st->ypos = g.vars[VAR_V5_TALK_STRING_Y];
        if (st->ypos < 1) st->ypos = 1;
        if (st->xpos < 80) st->xpos = 80;
        if (st->xpos > SCREEN_W - 80) st->xpos = SCREEN_W - 80;
    }
    xpos = st->xpos;
    center = st->center;
    text_color = charset_color;
    set_cur_id(st->charset ? st->charset : g.string[0].t_charset);
    if (g.talk_delay) return;
    if (have_msg == 1) { stop_talk(); return; }
    if (a && a->room == g.room) { actor_animate_frame(a, a->talkStartFrame); use_talk_anims = 1; }
    g.talk_delay = 60;
    if (!keep_text) restore_charset_bg();
    maxwidth = st->right - xpos;
    if (center) { if (maxwidth > next_left) maxwidth = next_left; maxwidth *= 2; }
    add_linebreaks(msg + msg_pos, maxwidth);
    start_left = xpos;
    if (center) next_left -= line_width(msg + msg_pos) / 2;
    if (next_left < 0) next_left = 0;
    for (;;) {
        c = msg[msg_pos++];
        if (c == 0) { have_msg = 1; keep_text = 0; break; }
        if (c == 13) { new_line(center, xpos); continue; }
        if (IS_ESC(c)) {
            c = msg[msg_pos++];
            if (c == 1) { new_line(center, xpos); continue; }
            if (c == 2) { have_msg = 0; keep_text = 1; break; }
            if (c == 3) { keep_text = 0; break; }      /* wait: next page after the delay */
            if (c == 8) continue;
            if (c == 9) { int f = rd16(msg + msg_pos); msg_pos += 2; if (a) actor_animate_frame(a, f); continue; }
            if (c == 12) { int col = rd16(msg + msg_pos); msg_pos += 2; text_color = col == 0xFF ? charset_color : col; continue; }
            if (c == 14) { set_cur_id(msg[msg_pos]); msg_pos += 2; continue; }
            msg_pos += 2;
            continue;
        }
        next_left += draw_char(talk_layer, next_left, next_top, c, 0);
        g.talk_delay += g.vars[VAR_CHARINC];
    }
    g.vars[VAR_HAVE_MSG] = have_msg;
}

/* ScummVM drawString(1, msg): print immediately at string slot 1's position. */
static void draw_string(const u8 *m) {
    StringTab *st = &g.string[1];
    u8 buf[512];
    int i = 0, c, x, y, center = st->center;
    convert_message(m, buf, sizeof buf);
    set_cur_id(st->charset ? st->charset : g.string[1].t_charset);
    text_color = st->color;
    x = center ? st->xpos - line_width(buf) / 2 : st->xpos;
    y = st->ypos + g.screen_top;
    while ((c = buf[i++]) != 0) {
        if (IS_ESC(c)) {
            c = buf[i++];
            if (c == 1) { y += font_height; x = center ? st->xpos - line_width(buf + i) / 2 : st->xpos; continue; }
            if (c == 1 || c == 2 || c == 3 || c == 8) continue;
            if (c == 12) { int col = rd16(buf + i); text_color = col == 0xFF ? st->color : col; }
            if (c == 14) set_cur_id(buf[i]);
            i += 2;
            continue;
        }
        if (c == 13) { y += font_height; x = center ? st->xpos - line_width(buf + i) / 2 : st->xpos; continue; }
        x += draw_char(string_layer, x, y, c, 0);
    }
}

void text_clear_strings(void) {
    if (string_bottom > string_top)
        memset(string_layer + string_top * SCREEN_W, 0xFF, (string_bottom - string_top) * SCREEN_W);
    string_top = SCREEN_H; string_bottom = 0;
}

/* drawBox: filled rectangle in screen coordinates (kept with drawString output). */
void text_fill_rect(int x, int y, int x2, int y2, int color) {
    int i, j;
    if (x > x2) { i = x; x = x2; x2 = i; }
    if (y > y2) { i = y; y = y2; y2 = i; }
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x2 >= SCREEN_W) x2 = SCREEN_W - 1;
    if (y2 >= SCREEN_H) y2 = SCREEN_H - 1;
    mark_rows(string_layer, y, y2 + 1);
    for (j = y; j <= y2; j++)
        for (i = x; i <= x2; i++) string_layer[j * SCREEN_W + i] = color;
}

void text_print_string(int slot, const u8 *m) {
    switch (slot) {
    case 0: actor_talk(m); break;
    case 1: draw_string(m); break;
    default: LOG("message (slot %d): %s", slot, (const char *)m); break;
    }
}

/* Compose text layers onto the frame (SCUMM colours mapped by `map`). */
static void compose(const u8 *layer, int top, int bottom) {
    /* layers are word aligned (SCREEN_W is a multiple of 4): skip empty words quickly */
    const u32 *w = (const u32 *)(layer + top * SCREEN_W), *end = (const u32 *)(layer + bottom * SCREEN_W);
    const u8 *map = g.room_palette_map;
    for (; w < end; w++) {
        if (*w != 0xFFFFFFFFu) {
            const u8 *p = (const u8 *)w;
            u8 *f = g.fb + (p - layer);
            if (p[0] != 0xFF) f[0] = map[p[0] & 31];
            if (p[1] != 0xFF) f[1] = map[p[1] & 31];
            if (p[2] != 0xFF) f[2] = map[p[2] & 31];
            if (p[3] != 0xFF) f[3] = map[p[3] & 31];
        }
    }
}

void text_draw(void) {
    if (string_bottom > string_top) compose(string_layer, string_top, string_bottom);
    if (talk_bottom > talk_top) compose(talk_layer, talk_top, talk_bottom);
}

/* Draw text for verbs directly (used by verb.c). Returns the width drawn. */
/* Draw verb text straight into the frame (colours mapped), or just measure it if fb is 0. */
int text_draw_verb(u8 *fb, int x, int y, const u8 *s, int color, int charset) {
    int c, x0 = x, save = cur_charset;
    set_cur_id(charset ? charset : g.string[0].t_charset);
    if (!fb) {                                      /* measure: the widest line */
        int w = 0, lw;
        verb_mode = 1;
        for (;;) {
            lw = line_width(s);
            if (lw > w) w = lw;
            while (*s && !(IS_ESC(*s) && (s[1] == 1 || s[1] == 8)))
                s += !IS_ESC(*s) ? 1 : (*s == 0xFF && s[1] != 2 && s[1] != 3) ? 4 : 2;
            if (!*s) break;
            s += 2;
        }
        verb_mode = 0;
        set_cur_id(save);
        return w;
    }
    text_color = color;
    draw_map = g.room_palette_map;
    while ((c = *s++) != 0) {
        if (IS_ESC(c)) {
            int code = *s++;
            if (code == 1 || code == 8) { x = x0; y += font_height; continue; }   /* ScummVM drawString: 8 = newline in verbs */
            if (c == 0xFF && code != 2 && code != 3 && code != 8) s += 2;
            continue;
        }
        x += draw_char(fb, x, y, c, 0);
    }
    draw_map = 0;
    set_cur_id(save);
    return x - x0;
}

int text_font_height(void) { return font_height; }
int text_have_msg(void) { return have_msg; }
const u8 *text_current_msg(int *actor) { *actor = talking_actor; return msg; }

/* After loading a save game: no message in progress, nothing on screen. */
void text_reset(void) {
    have_msg = 0;
    keep_text = 0;
    talking_actor = 0xFF;
    g.talk_delay = 0;
    restore_charset_bg();
    text_clear_strings();
}
