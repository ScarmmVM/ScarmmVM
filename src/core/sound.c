/* Sound: ScummVM Player_V4A behaviour on top of the TFMX player (tfmx.c).
 * An AM resource's byte 9 picks a TFMX song (music player) or an SFX entry (effects player)
 * through monkeyCommands. The music signal answers isSoundRunning; the music timer
 * (VAR_MUSIC_TIMER) is elapsed song time / 357 ms, as in Player_V4A::getMusicTimer. */
#include "scumm.h"
#include "tfmx.h"

static const s8 monkey_commands[52] = {
     -1,  -2,  -3,  -4,  -5,  -6,  -7,  -8,
     -9, -10, -11, -12, -13, -14,  18,  17,
    -17, -18, -19, -20, -21, -22, -23, -24,
    -25, -26, -27, -28, -29, -30, -31, -32,
    -33,  16, -35,   0,   1,   2,   3,   7,
      8,  10,  11,   4,   5,  14,  15,  12,
      6,  13,   9,  19
};

static int music_id, loaded;
static u16 music_signal;
static u32 music_start;
static int sfx_slot[4];

void sound_init(void) {
    int mlen = plat_file_size("Music/mdat"), slen = plat_file_size("Music/smpl");
    u8 *m;
    s8 *s;
    if (mlen <= 0 || slen <= 0) { LOG("sound: no Music/mdat or Music/smpl: silent"); return; }
    m = plat_alloc(mlen);
    s = plat_alloc(slen);
    if (!m || !s) { LOG("sound: out of memory: silent"); return; }
    plat_read("Music/mdat", 0, m, mlen);
    plat_read("Music/smpl", 0, s, slen);
    if (!tfmx_load(m, mlen, s, slen)) { LOG("sound: bad TFMX module"); return; }
    tfmx_music.signal = &music_signal;
    loaded = 1;
    plat_audio_start();
}

static int sound_command(int nr) {
    char name[32];
    u8 hdr[10];
    if (nr <= 0 || nr >= g.num_sounds || !g.sound_room[nr]) return -100;
    res_room_path(name, g.sound_room[nr]);
    if (plat_read(name, 8 + g.sound_offs[nr], hdr, 10) != 10) return -100;   /* e.g. room 94 absent */
    if (hdr[9] >= sizeof monkey_commands) return -100;
    return monkey_commands[hdr[9]];
}

void sound_start(int nr) {
    int cmd = sound_command(nr);
    if (cmd == -100 || !loaded) return;
    plat_audio_lock();
    if (cmd < 0) {                      /* sound effect */
        int chan;
        if (tfmx_sfx.song < 0) tfmx_do_song(&tfmx_sfx, 0x18);    /* empty song: sets up timing */
        tfmx_sfx.playing = 1;
        chan = tfmx_do_sfx(&tfmx_sfx, -cmd - 1);
        if (chan >= 0 && chan < 4) sfx_slot[chan] = nr;
    } else {                            /* song */
        tfmx_do_song(&tfmx_music, cmd);
        music_signal = 2;
        music_id = nr;
        music_start = plat_millis();
    }
    plat_audio_unlock();
}

void sound_stop(int nr) {
    int i;
    if (!nr || !loaded) return;
    plat_audio_lock();
    if (nr == music_id) {
        music_id = 0;
        tfmx_stop_song(&tfmx_music);
        music_signal = 0;
    } else {
        for (i = 0; i < 4; i++)
            if (sfx_slot[i] == nr) { sfx_slot[i] = 0; tfmx_stop_macro(&tfmx_sfx, i); }
    }
    plat_audio_unlock();
}

void sound_stop_all(void) {
    if (!loaded) { music_id = 0; return; }
    plat_audio_lock();
    tfmx_stop_song(&tfmx_music);
    music_signal = 0;
    music_id = 0;
    tfmx_stop_song(&tfmx_sfx);
    memset(sfx_slot, 0, sizeof sfx_slot);
    plat_audio_unlock();
}

int sound_running(int nr) {
    if (!loaded) return 0;              /* no player: songs count as finished */
    return nr == music_id ? music_signal : 0;
}

void sound_update(void) {
    if (!loaded) { g.vars[VAR_MUSIC_TIMER] = music_id ? 2000 : 0; return; }   /* as ScummVM without data */
    g.vars[VAR_MUSIC_TIMER] = music_id ? (plat_millis() - music_start) / 357 : 0;
}

void sound_save_state(u8 **wp) {
    u32 id = music_id;
    memcpy(*wp, &id, 4); *wp += 4;
}

void sound_load_state(const u8 **rp, const u8 *end) {
    u32 id = 0;
    if (*rp + 4 <= end) { memcpy(&id, *rp, 4); *rp += 4; }
    sound_stop_all();
    if (id) sound_start(id);
}
