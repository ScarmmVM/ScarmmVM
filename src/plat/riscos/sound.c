/* ScarmmVM RISC OS sound: a SoundDMA Level 1 handler that renders the 8 Paula voices of the two
 * TFMX players (music, effects) straight into 8 VIDC1 channels as logarithmic bytes.
 * Samples are converted to VIDC log format once; volume is a log-domain subtraction. */
#include "swi.h"
#include "../../core/scumm.h"
#include "../../core/tfmx.h"

#define Sound_Configure 0x40140
#define Sound_Enable    0x40141
#define Sound_Stereo    0x40142
#define OS_IntOn        0x13
#define OS_IntOff       0x14

#define NCHAN   8
#define PERIOD  64              /* us per sample per channel (15.6 kHz) */
#define BUFLEN  208             /* samples per channel per buffer */

extern u32 snd_level1_block[];
static int old_cfg[5], installed, sound_test;
volatile int snd_dbg_calls, snd_dbg_period;
static int att_table[65];       /* volume 0..64 -> attenuation in log steps x2 (0xFF = mute) */
static int voice_left[2];       /* samples until the next TFMX tick, per player */

/* VIDC1 log scale (RISC OS SoundDMA convtable): value of magnitude index m = 0..127 */
static int mu_value(int m) {
    int chord = m >> 4, point = m & 15, v = 0, c;
    for (c = 0; c < chord; c++) v += 16 << c;
    return v + point * (1 << chord);
}

static int mu_index(int lin) {          /* largest m with mu_value(m) <= lin */
    int lo = 0, hi = 127;
    while (lo < hi) {
        int mid = (lo + hi + 1) >> 1;
        if (mu_value(mid) <= lin) lo = mid; else hi = mid - 1;
    }
    return lo;
}

/* Convert the Amiga 8-bit samples to VIDC log bytes in place: bit 0 sign, bits 1-7 magnitude. */
static void convert_samples(s8 *s, u32 n) {
    u8 map[256];
    int i;
    for (i = 0; i < 256; i++) {
        int v = (s8)i, mag = v < 0 ? -v : v;
        map[i] = (u8)((mu_index(mag * 32) << 1) | (v < 0));
    }
    for (; n; n--, s++) *s = (s8)map[(u8)*s];
}

static void build_att_table(void) {
    int vol, top = mu_value(120);
    att_table[0] = 0xFF;
    for (vol = 1; vol <= 64; vol++) att_table[vol] = (120 - mu_index(top * vol / 64)) << 1;
}

/* Render n samples of one Paula voice into a VIDC channel (stride `inc`), into a buffer that
 * is already zeroed. The inner loop runs in segments up to the end of the current sample, so it
 * has no end check: load, attenuate, clamp, store, step. Position is 16.16 in one register. */
static void render_voice(PaulaVoice *ch, const u8 *smp, u8 *p, int n, int inc, u32 step) {
    int att;
    u32 pos;
    if (!ch->active || ch->period <= 0 || !ch->len || ch->volume == 0 || !step) return;
    att = att_table[ch->volume > 64 ? 64 : ch->volume];
    pos = (ch->off << 16) | ch->frac;
    while (n > 0) {
        u32 end = ch->len << 16;
        int k;
        const u8 *base;
        if (pos >= end) {
            pos -= end;
            ch->dma_count++;
            ch->data = ch->rep;
            ch->len = ch->rep_len;
            if (!ch->len) { ch->off = ch->frac = 0; return; }
            if (pos >= (ch->len << 16)) pos = 0;
            continue;
        }
        k = (end - pos + step - 1) / step;           /* samples until the end of this sample */
        if (k > n) k = n;
        n -= k;
        base = smp + ch->data;
        if (att == 0) {
            do { *p = base[pos >> 16]; p += inc; pos += step; } while (--k);
        } else {
            do {
                int b = base[pos >> 16] - att;
                *p = b < 0 ? 0 : (u8)b;
                p += inc;
                pos += step;
            } while (--k);
        }
    }
    ch->off = pos >> 16;
    ch->frac = pos & 0xFFFF;
}

/* Called from the Level 1 handler (IRQ mode, IRQs off): fill one DMA buffer. */
void vidc_fill(u8 *buf, u8 *end, int inc, int period) {
    Tfmx *players[2];
    const u8 *smp = (const u8 *)tfmx_samples();
    int n = (end - buf) / inc, done = 0, k, v;
    players[0] = &tfmx_music;
    players[1] = &tfmx_sfx;
    snd_dbg_calls++;
    snd_dbg_period = period;
    if (period < 8 || period > 255) period = PERIOD;   /* defensive: never divide by ~0 */
    memset(buf, 0, end - buf);                       /* LDM/STM fast; silent voices then cost nothing */
    if (!smp || inc < NCHAN || sound_test == 1) return;
    while (done < n) {
        int chunk = n - done;
        for (k = 0; k < 2; k++) {
            if (voice_left[k] <= 0) {
                /* TFMX ticks every cia/709379 s = cia * 1.40968 / period samples */
                voice_left[k] += (int)((u32)players[k]->cia_interval * 1410u / ((u32)period * 1000u));
                if (voice_left[k] <= 0) voice_left[k] = 1;
                tfmx_interrupt(players[k]);
            }
            if (voice_left[k] < chunk) chunk = voice_left[k];
        }
        for (k = 0; k < 2; k++)
            for (v = 0; v < 4; v++) {
                PaulaVoice *ch = &players[k]->voice[v];
                u32 step = ch->period > 0 ? ((u32)period * 232449u) / (u32)ch->period : 0;
                render_voice(ch, smp, buf + done * inc + k * 4 + v, chunk, inc,
                             players[k]->playing ? step : 0);
            }
        for (k = 0; k < 2; k++) voice_left[k] -= chunk;
        done += chunk;
    }
}

static int sysvar_set(const char *name) {
    char buf[8];
    int r[6] = { (int)name, (int)buf, sizeof buf, 0, 0 };
    if (swix(0x23, r)) return 0;            /* OS_ReadVarVal: error if not set */
    return r[2] > 0;
}

void plat_audio_start(void) {
    int r[6] = { 0 }, i;
    if (sysvar_set("ScarmmVM$NoSound")) return;
    if (sysvar_set("ScarmmVM$SoundTest")) sound_test = 1;
    static const int pan[8] = { 64, -64, -64, 64, 64, -64, -64, 64 };  /* Paula: 0,3 right */
    if (installed || !tfmx_samples()) return;
    build_att_table();
    convert_samples((s8 *)tfmx_samples(), tfmx_samples_len());
    r[0] = 0; r[1] = 0; r[2] = 0; r[3] = 0; r[4] = 0;                 /* read current settings */
    if (swix(Sound_Configure, r)) return;
    for (i = 0; i < 5; i++) old_cfg[i] = r[i];
    if (old_cfg[3]) {                                                 /* keep the system log tables */
        snd_level1_block[2] = ((u32 *)old_cfg[3])[2];
        snd_level1_block[3] = ((u32 *)old_cfg[3])[3];
    }
    r[0] = NCHAN; r[1] = BUFLEN; r[2] = PERIOD; r[3] = (int)snd_level1_block; r[4] = 0;
    if (swix(Sound_Configure, r)) return;
    for (i = 0; i < NCHAN; i++) { r[0] = i + 1; r[1] = pan[i]; swix(Sound_Stereo, r); }
    r[0] = 2; swix(Sound_Enable, r);
    installed = 1;
}

void plat_audio_stop(void) {
    int r[6] = { 0 };
    if (!installed) return;
    r[0] = old_cfg[0]; r[1] = old_cfg[1]; r[2] = old_cfg[2]; r[3] = old_cfg[3]; r[4] = old_cfg[4];
    swix(Sound_Configure, r);
    installed = 0;
}

void plat_audio_lock(void) { int r[6] = { 0 }; if (installed) swix(OS_IntOff, r); }
void plat_audio_unlock(void) { int r[6] = { 0 }; if (installed) swix(OS_IntOn, r); }
