/* Resource loading from the ScarmmVM data directory (tools/mkdata.py). */
#include "scumm.h"

Engine g;

/* Rooms are grouped by decade (Rooms/d3/r033): RISC OS 3.10 directories hold at most 77 entries. */
void res_room_path(char *buf, int room) {
    fmt(buf, 32, "Rooms/d%d/r%03d", room / 10, room);
}
#define room_file_name res_room_path

/* Walk SCUMM small-header blocks (u32 size, 2-char tag) in [start, end) for `tag`. */
const u8 *find_block(const u8 *start, const u8 *end, const char *tag) {
    while (start + 6 <= end) {
        u32 size = rd32(start);
        if (size < 6 || start + size > end) return 0;
        if (start[4] == tag[0] && start[5] == tag[1]) return start;
        start += size;
    }
    return 0;
}

static void read_list(const u8 *b, u8 *rooms, u32 *offs, int *count, int max) {
    int i, n = rd16(b + 6);
    if (n > max) FATAL("index list too long (%d)", n);
    for (i = 0; i < n; i++) {
        rooms[i] = b[8 + i * 5];
        offs[i] = rd32(b + 9 + i * 5);
    }
    *count = n;
}

void res_init(void) {
    int size = plat_file_size("Index"), i;
    u8 *idx;
    const u8 *b, *end;
    if (size <= 0) FATAL("data: Index missing");
    idx = plat_alloc(size);
    plat_read("Index", 0, idx, size);
    end = idx + size;
    for (b = idx; b + 6 <= end; b += rd32(b)) {
        if (rd32(b) < 6) FATAL("bad index block");
        if (b[4] == '0' && b[5] == 'R') {
            int n = rd16(b + 6);
            for (i = 0; i < n && i < NUM_ROOMS; i++) g.room_disk[i] = b[8 + i * 5];
        } else if (b[4] == '0' && b[5] == 'S') {
            read_list(b, g.script_room, g.script_offs, &g.num_scripts, NUM_SCRIPTS);
        } else if (b[4] == '0' && b[5] == 'N') {
            read_list(b, g.sound_room, g.sound_offs, &g.num_sounds, NUM_SOUNDS);
        } else if (b[4] == '0' && b[5] == 'C') {
            read_list(b, g.costume_room, g.costume_offs, &g.num_costumes, NUM_COSTUMES);
        } else if (b[4] == '0' && b[5] == 'O') {
            int n = rd16(b + 6);
            for (i = 0; i < n && i < NUM_GLOBAL_OBJECTS; i++) {
                const u8 *e = b + 8 + i * 4;
                g.class_data[i] = e[0] | (e[1] << 8) | (e[2] << 16);
                g.owner[i] = e[3] & 15;
                g.state[i] = e[3] >> 4;
            }
        }
    }
    plat_free(idx);
    if (plat_read("Palettes", 0, g.palettes, sizeof g.palettes) != (int)sizeof g.palettes)
        FATAL("data: Palettes missing");
    LOG("index: %d scripts, %d costumes, %d sounds", g.num_scripts, g.num_costumes, g.num_sounds);
}

u8 *res_load_room_file(int room, int *size) {
    char name[32];
    u8 *buf;
    room_file_name(name, room);
    *size = plat_file_size(name);
    if (*size <= 0) FATAL("room %d missing", room);
    buf = plat_alloc(*size);
    if (!buf) FATAL("out of memory loading room %d", room);
    plat_read(name, 0, buf, *size);
    return buf;
}

/* Load a block stored in some room file at `offs` from that room's RO block. */
static u8 *load_block(int room, u32 offs, const char *tag, int num) {
    char name[32];
    u8 hdr[6];
    u8 *buf;
    u32 size;
    room_file_name(name, room);
    if (plat_read(name, 8 + offs, hdr, 6) != 6 || hdr[4] != tag[0] || hdr[5] != tag[1])
        FATAL("%s %d: no %s block in room %d at %d", tag, num, tag, room, (int)offs);
    size = rd32(hdr);
    buf = plat_alloc(size);
    if (!buf) FATAL("out of memory loading %s %d", tag, num);
    plat_read(name, 8 + offs, buf, size);
    return buf;
}

u8 *res_script(int n) {
    if (n <= 0 || n >= g.num_scripts || !g.script_room[n]) FATAL("bad global script %d", n);
    if (!g.scripts[n]) g.scripts[n] = load_block(g.script_room[n], g.script_offs[n], "SC", n);
    return g.scripts[n];
}

u8 *res_costume(int n) {
    if (n <= 0 || n >= g.num_costumes || !g.costume_room[n]) FATAL("bad costume %d", n);
    if (!g.costumes[n]) g.costumes[n] = load_block(g.costume_room[n], g.costume_offs[n], "CO", n);
    return g.costumes[n];
}

u8 *res_charset(int n) {
    char name[16];
    int size;
    if (n < 1 || n >= NUM_CHARSETS) FATAL("bad charset %d", n);
    if (!g.charsets[n]) {
        fmt(name, sizeof name, "Charsets/c%d", n);
        size = plat_file_size(name);
        if (size <= 0) FATAL("charset %d missing", n);
        g.charsets[n] = plat_alloc(size);
        plat_read(name, 0, g.charsets[n], size);
    }
    return g.charsets[n];
}
