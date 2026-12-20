/* TFMX player + Paula voice model, ported from ScummVM audio/mods/tfmx.cpp and paula.cpp (GPL).
 * Two players share the module data: one for music, one for sound effects (Player_V4A).
 * The front end calls tfmx_mix() (or its own per-voice renderer) from its audio callback. */
#include "scumm.h"
#include "tfmx.h"

static const u16 note_intervals[64] = {
    1710, 1614, 1524, 1438, 1357, 1281, 1209, 1141, 1077, 1017,  960,  908,
     856,  810,  764,  720,  680,  642,  606,  571,  539,  509,  480,  454,
     428,  404,  381,  360,  340,  320,  303,  286,  270,  254,  240,  227,
     214,  202,  191,  180,  170,  160,  151,  143,  135,  127,  120,  113,
     214,  202,  191,  180,  170,  160,  151,  143,  135,  127,  120,  113,
     214,  202,  191,  180
};

#define PAL_CIA_VAL   11822
#define NTSC_CIA_VAL  14320
#define CIA_BASE_INTERVAL 0x1B51F8

/* module data (shared) */
static const u8 *mdat;          /* "mdatData": indexable with file offsets */
static u32 mdat_len;
static u16 header_flags;
static struct { u16 start, end, tempo; } subsong[32];
static u32 trackstep_offset, sfx_table_offset, pattern_offset[128], macro_offset[128];
static s8 *smpl;
static u32 smpl_len;

Tfmx tfmx_music, tfmx_sfx;

static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
static u32 be16(const u8 *p) { return (p[0] << 8) | p[1]; }

/* ------------------------------------------------------------------ Paula */
static void paula_disable(Tfmx *t, int v) { t->voice[v].active = 0; }
static void paula_enable(Tfmx *t, int v) {
    PaulaVoice *ch = &t->voice[v];
    ch->data = ch->rep; ch->len = ch->rep_len; ch->off = 0; ch->frac = 0; ch->active = 1;
}
static void paula_set_start(Tfmx *t, int v, u32 off) {
    if (off + 2 > smpl_len) off = 0;
    t->voice[v].rep = off;
}
static void paula_set_len(Tfmx *t, int v, u32 len) { t->voice[v].rep_len = 2 * (len & 0x3FFF); }

/* ------------------------------------------------------------------ helpers */
static void clear_effects(TfmxChannel *c) { c->addBeginLength = 0; c->envSkip = 0; c->vibLength = 0; c->portaDelta = 0; }
static void halt_macro(TfmxChannel *c) { c->macroRun = 0; c->dmaIntCount = 0; }
static void unlock_macro_channel(TfmxChannel *c) {
    c->customMacroValid = 0; c->customMacroIndex = 0; c->customMacroPrio = 0; c->sfxLocked = 0; c->sfxLockTime = -1;
}
static void init_macro(TfmxChannel *c) {
    c->macroStep = 0; c->macroWait = 0; c->macroRun = 1; c->macroSfxRun = 0; c->macroLoopCount = 0xFF;
    c->dmaIntCount = 0; c->deferWait = 0; c->macroReturnOffset = 0; c->macroReturnStep = 0;
}
static void init_pattern(TfmxPattern *p, u8 cmd, s8 expose, u32 offset) {
    p->command = cmd; p->offset = offset; p->expose = expose; p->step = 0; p->wait = 0;
    p->loopCount = 0xFF; p->savedOffset = 0; p->savedStep = 0;
}
static void set_note_macro(TfmxChannel *c, u32 note, int fineTune) {
    u32 noteInt = note_intervals[note & 0x3F];
    u16 ft = (u16)(fineTune + c->fineTune + (1 << 8));
    c->refPeriod = (u16)((noteInt * ft) >> 8);
    if (!c->portaDelta) c->period = c->refPeriod;
}
static void init_fade(Tfmx *t, u8 tempo, s8 endVol) {
    t->fadeCount = t->fadeSkip = tempo;
    t->fadeEndVolume = endVol;
    if (tempo) {
        int diff = t->fadeEndVolume - t->volume;
        t->fadeDelta = diff ? (diff > 0 ? 1 : -1) : 0;
    } else {
        t->volume = endVol;
        t->fadeDelta = 0;
    }
}
static void set_int_freq(Tfmx *t, u32 cia) { t->cia_interval = cia; }

static void stop_song(Tfmx *t, int stopAudio) {
    int i;
    t->song = -1;
    for (i = 0; i < TFMX_PATTERNS; i++) { t->pattern[i].command = 0xFF; t->pattern[i].expose = 0; }
    if (stopAudio) {
        t->playing = 0;
        for (i = 0; i < 4; i++) {
            TfmxChannel *c = &t->chan[i];
            clear_effects(c); unlock_macro_channel(c); halt_macro(c);
            c->note = 0; c->volume = 0; c->macroSfxRun = -1; c->vibValue = 0;
            c->sampleStart = 0; c->sampleLen = 2; c->refPeriod = 4; c->period = 4;
            paula_disable(t, i);
        }
    }
}

/* ------------------------------------------------------------------ commands */
static void note_command(Tfmx *t, u8 note, u8 p1, u8 p2, u8 p3) {
    TfmxChannel *c = &t->chan[p2 & 3];
    if (note == 0xFC) {
        c->sfxLocked = p1 != 0;
        c->sfxLockTime = p3;
    } else if (c->sfxLocked) {
    } else if (note < 0xC0) {
        c->prevNote = c->note;
        c->note = note;
        c->macroOffset = macro_offset[p1 & 127];
        c->relVol = p2 >> 4;
        c->fineTune = (s8)p3;
        init_macro(c);
        c->keyUp = 0;
    } else if (note < 0xF0) {
        c->portaSkip = p1;
        c->portaCount = 1;
        if (!c->portaDelta) c->portaValue = c->refPeriod;
        c->portaDelta = p3;
        c->note = note & 0x3F;
        c->refPeriod = note_intervals[c->note];
    } else switch (note) {
        case 0xF5: c->keyUp = 1; break;
        case 0xF6: c->vibLength = p1 & 0xFE; c->vibCount = p1 / 2; c->vibDelta = p3; c->vibValue = 0; break;
        case 0xF7: c->envDelta = p1; c->envCount = c->envSkip = (p2 >> 4) + 1; c->envEndVolume = p3; break;
        default: break;
    }
}

static void effects(Tfmx *t, TfmxChannel *c) {
    if (c->addBeginLength) {
        c->sampleStart += c->addBeginDelta;
        paula_set_start(t, c->paulaChannel, c->sampleStart);
        if (!(--c->addBeginCount)) {
            c->addBeginCount = c->addBeginLength;
            c->addBeginDelta = -c->addBeginDelta;
        }
    }
    if (c->vibLength) {
        c->vibValue += c->vibDelta;
        if (--c->vibCount == 0) {
            c->vibCount = c->vibLength;
            c->vibDelta = -c->vibDelta;
        }
        if (!c->portaDelta)
            c->period = (u16)(((u32)c->refPeriod * (u16)((1 << 11) + c->vibValue)) >> 11);
    }
    if (c->portaDelta && !(--c->portaCount)) {
        int reset = 1;
        u16 period = c->refPeriod, pv = c->portaValue;
        c->portaCount = c->portaSkip;
        if (period > pv) {
            pv = ((u32)pv * (u16)((1 << 8) + c->portaDelta)) >> 8;
            reset = period <= pv;
        } else if (period < pv) {
            pv = ((u32)pv * (u16)((1 << 8) - c->portaDelta)) >> 8;
            reset = period >= pv;
        }
        if (reset) { c->portaDelta = 0; c->portaValue = period & 0x7FF; }
        else c->period = c->portaValue = pv & 0x7FF;
    }
    if (c->envSkip && !c->envCount--) {
        s8 endVol = c->envEndVolume, vol = c->volume;
        int reset;
        c->envCount = c->envSkip;
        if (endVol > vol) { vol += c->envDelta; reset = endVol <= vol; }
        else { vol -= c->envDelta; reset = vol <= 0 || endVol >= vol; }
        if (reset) { c->envSkip = 0; vol = endVol; }
        c->volume = vol;
    }
    if (t->fadeDelta && !(--t->fadeCount)) {
        t->fadeCount = t->fadeSkip;
        t->volume += t->fadeDelta;
        if (t->volume == t->fadeEndVolume) t->fadeDelta = 0;
    }
    t->voice[c->paulaChannel].volume = (u8)((t->volume * c->volume) >> 6);
}

static void macro_run(Tfmx *t, TfmxChannel *c) {
    int deferWait = c->deferWait;
    for (;;) {
        const u8 *m = mdat + c->macroOffset + 4 * c->macroStep;
        c->macroStep++;
        switch (m[0]) {
        case 0x00:
            clear_effects(c);
            /* fall through */
        case 0x13:
            paula_disable(t, c->paulaChannel);
            c->deferWait = deferWait = m[1] != 0;
            if (deferWait) { c->period = 4; paula_set_len(t, c->paulaChannel, 1); }
            if (m[2] || m[3]) {
                c->volume = (m[2] ? 0 : c->relVol * 3) + m[3];
                t->voice[c->paulaChannel].volume = c->volume;
            }
            continue;
        case 0x01:
            c->dmaIntCount = 0;
            t->voice[c->paulaChannel].period = c->period;
            paula_enable(t, c->paulaChannel);
            c->deferWait = deferWait = 0;
            continue;
        case 0x02:
            c->addBeginLength = 0;
            c->sampleStart = be32(m) & 0xFFFFFF;
            paula_set_start(t, c->paulaChannel, c->sampleStart);
            continue;
        case 0x03:
            c->sampleLen = be16(m + 2);
            paula_set_len(t, c->paulaChannel, c->sampleLen);
            continue;
        case 0x04:
            c->macroWait = be16(m + 2);
            break;
        case 0x10:
            if (c->keyUp) continue;
            /* fall through */
        case 0x05:
            if (c->macroLoopCount != 0) {
                if (c->macroLoopCount == 0xFF) c->macroLoopCount = m[1];
                c->macroStep = be16(m + 2);
            }
            c->macroLoopCount--;
            continue;
        case 0x06:
            c->macroOffset = macro_offset[m[1] & 127];
            c->macroStep = be16(m + 2);
            c->macroLoopCount = 0xFF;
            continue;
        case 0x07:
            c->macroRun = 0;
            c->macroStep--;
            return;
        case 0x08: set_note_macro(c, c->note + m[1], (s16)be16(m + 2)); break;
        case 0x09: set_note_macro(c, m[1], (s16)be16(m + 2)); break;
        case 0x0A: clear_effects(c); continue;
        case 0x0B:
            c->portaSkip = m[1];
            c->portaCount = 1;
            if (!c->portaDelta) c->portaValue = c->refPeriod;
            c->portaDelta = be16(m + 2);
            continue;
        case 0x0C:
            c->vibLength = m[1];
            c->vibCount = m[1] / 2;
            c->vibDelta = (s8)m[3];
            if (!c->portaDelta) { c->period = c->refPeriod; c->vibValue = 0; }
            continue;
        case 0x0D:
            if (m[2] == 0xFE) set_note_macro(c, c->note + m[1], 0);
            c->volume = c->relVol * 3 + m[3];
            continue;
        case 0x0E:
            if (m[2] == 0xFE) set_note_macro(c, c->note + m[1], 0);
            c->volume = m[3];
            continue;
        case 0x0F:
            c->envDelta = m[1];
            c->envCount = c->envSkip = m[2];
            c->envEndVolume = m[3];
            continue;
        case 0x11:
            c->addBeginLength = c->addBeginCount = m[1];
            c->addBeginDelta = (s16)be16(m + 2);
            c->sampleStart += c->addBeginDelta;
            paula_set_start(t, c->paulaChannel, c->sampleStart);
            continue;
        case 0x12:
            c->sampleLen += (s16)be16(m + 2);
            paula_set_len(t, c->paulaChannel, c->sampleLen);
            continue;
        case 0x14:
            if (c->keyUp || c->macroLoopCount == 0) { c->macroLoopCount = 0xFF; continue; }
            else if (c->macroLoopCount == 0xFF) c->macroLoopCount = m[3];
            c->macroLoopCount--;
            c->macroStep--;
            return;
        case 0x15:
            c->macroReturnOffset = c->macroOffset;
            c->macroReturnStep = c->macroStep;
            c->macroOffset = macro_offset[m[1] & 127];
            c->macroStep = be16(m + 2);
            continue;
        case 0x16:
            c->macroOffset = c->macroReturnOffset;
            c->macroStep = c->macroReturnStep;
            continue;
        case 0x17:
            c->refPeriod = be16(m + 2);
            if (!c->portaDelta) c->period = c->refPeriod;
            continue;
        case 0x18: {
            u16 temp = be16(m + 2);
            c->sampleStart += temp & 0xFFFE;
            c->sampleLen -= temp / 2;
            paula_set_start(t, c->paulaChannel, c->sampleStart);
            paula_set_len(t, c->paulaChannel, c->sampleLen);
            continue;
        }
        case 0x19:
            c->addBeginLength = 0;
            c->sampleStart = 0;
            c->sampleLen = 1;
            paula_set_start(t, c->paulaChannel, 0);
            paula_set_len(t, c->paulaChannel, 1);
            continue;
        case 0x1A:
            c->dmaIntCount = be16(m + 2) + 1;
            c->macroRun = 0;
            t->voice[c->paulaChannel].dma_count = 0;
            break;
        case 0x1C:
            if (c->note > m[1]) c->macroStep = be16(m + 2);
            continue;
        case 0x1D:
            if (c->volume > m[1]) c->macroStep = be16(m + 2);
            continue;
        case 0x1F: set_note_macro(c, c->prevNote + m[1], (s16)be16(m + 2)); break;
        case 0x20:
            if (t->signal && m[1] == 0) *t->signal = be16(m + 2);
            continue;
        case 0x21:
            note_command(t, c->note, m[1], (c->relVol << 4) | m[2], m[3]);
            continue;
        default:
            break;
        }
        if (!deferWait) return;
    }
}

static int track_run(Tfmx *t, int incStep);

static int pattern_run(Tfmx *t, TfmxPattern *p) {
    for (;;) {
        const u8 *pp = mdat + p->offset + 4 * p->step;
        u8 cmd = pp[0];
        p->step++;
        if (cmd < 0xF0) {
            int doWait = 0;
            u8 noteCmd = cmd + p->expose, param3 = pp[3];
            if (cmd < 0xC0) {
                if (cmd >= 0x80) { p->wait = param3; param3 = 0; doWait = 1; }
                noteCmd &= 0x3F;
            }
            note_command(t, noteCmd, pp[1], pp[2], param3);
            if (doWait) return 0;
        } else {
            switch (cmd & 0xF) {
            case 0: p->command = 0xFF; p->step--; return 1;
            case 1:
                if (p->loopCount != 0) {
                    if (p->loopCount == 0xFF) p->loopCount = pp[1];
                    p->step = be16(pp + 2);
                }
                p->loopCount--;
                continue;
            case 2:
                p->offset = pattern_offset[pp[1] & 127];
                p->step = be16(pp + 2);
                continue;
            case 3: p->wait = pp[1]; return 0;
            case 14:
            case 4: p->command = 0xFF; p->step--; return 0;
            case 5:
                if (!t->chan[pp[2] & 3].sfxLocked) t->chan[pp[2] & 3].keyUp = 1;
                continue;
            case 6:
            case 7: note_command(t, cmd, pp[1], pp[2], pp[3]); continue;
            case 8:
                p->savedOffset = p->offset;
                p->savedStep = p->step;
                p->offset = pattern_offset[pp[1] & 127];
                p->step = be16(pp + 2);
                continue;
            case 9: p->offset = p->savedOffset; p->step = p->savedStep; continue;
            case 10: init_fade(t, pp[1], (s8)pp[3]); continue;
            case 11:
                init_pattern(&t->pattern[pp[2] & 7], pp[1], (s8)pp[3], pattern_offset[pp[1] & 127]);
                continue;
            case 12:
                t->chan[pp[2] & 3].sfxLocked = pp[1] != 0;
                t->chan[pp[2] & 3].sfxLockTime = pp[3];
                continue;
            case 13:
                if (t->signal && pp[1] == 0) *t->signal = be16(pp + 2);
                continue;
            case 15: continue;
            default: break;
            }
        }
    }
}

static int track_run(Tfmx *t, int incStep) {
    if (incStep) {
        if (t->posInd == t->stopInd) t->posInd = t->startInd;
        else t->posInd++;
    }
    for (;;) {
        const u8 *td = mdat + trackstep_offset + 16 * t->posInd;
        if (be16(td) != 0xEFFE) {
            int i;
            for (i = 0; i < 8; i++) {
                u8 patNum = td[i * 2];
                if (patNum < 0x80) init_pattern(&t->pattern[i], patNum, (s8)td[i * 2 + 1], pattern_offset[patNum]);
                else { t->pattern[i].command = patNum; t->pattern[i].expose = (s8)td[i * 2 + 1]; }
            }
            return 1;
        }
        switch (be16(td + 2)) {
        case 0: t->playing = 0; return 0;
        case 1:
            if (t->loopCount != 0) {
                if (t->loopCount < 0) t->loopCount = be16(td + 6);
                t->posInd = be16(td + 4);
                continue;
            }
            t->loopCount--;
            break;
        case 2: {
            u16 temp = be16(td + 6);
            t->patternCount = t->patternSkip = be16(td + 4);
            if (!(temp & 0x8000) && (temp & 0x1FF)) set_int_freq(t, temp & 0x1FF);
            break;
        }
        case 4: init_fade(t, td[5], (s8)td[7]); break;
        default: break;
        }
        if (t->posInd == t->stopInd) return 0;
        t->posInd++;
    }
}

static void advance_patterns(Tfmx *t) {
    int i;
restart:
    for (i = 0; i < TFMX_PATTERNS; i++) {
        TfmxPattern *p = &t->pattern[i];
        u8 cmd = p->command;
        if (cmd < 0x90) {
            if (!p->wait) {
                if (pattern_run(t, p)) {
                    if (track_run(t, 1)) goto restart;
                    else break;
                }
            } else {
                p->wait--;
            }
        } else if (cmd == 0xFE) {
            TfmxChannel *c = &t->chan[p->expose & 3];
            p->command = 0xFF;
            if (!c->sfxLocked) { halt_macro(c); paula_disable(t, c->paulaChannel); }
        }
    }
}

/* Tfmx::interrupt: one CIA tick. */
void tfmx_interrupt(Tfmx *t) {
    int i;
    if (!mdat) return;
    t->tickCount++;
    for (i = 0; i < 4; i++) {
        TfmxChannel *c = &t->chan[i];
        if (c->dmaIntCount && t->voice[i].dma_count >= c->dmaIntCount) {
            c->dmaIntCount = 0;
            c->macroRun = 1;
        }
    }
    for (i = 0; i < 4; i++) {
        TfmxChannel *c = &t->chan[i];
        if (c->sfxLockTime >= 0) c->sfxLockTime--;
        else { c->sfxLocked = 0; c->customMacroPrio = 0; }
        if (c->customMacroValid) {
            const u8 *n = c->customMacro;
            c->sfxLocked = 0;
            note_command(t, n[0], n[1], (n[2] & 0xF0) | (u8)i, n[3]);
            c->customMacroValid = 0;
            c->sfxLocked = c->customMacroPrio != 0;
        }
        if (c->macroSfxRun > 0) effects(t, c);
        if (c->macroRun) {
            if (!c->macroWait) macro_run(t, c);
            else c->macroWait--;
        }
        t->voice[i].period = c->period;
        if (c->macroSfxRun >= 0) c->macroSfxRun = 1;
    }
    if (t->song >= 0 && !t->patternCount--) {
        t->patternCount = t->patternSkip;
        advance_patterns(t);
    }
}

/* ------------------------------------------------------------------ public API */
static void init_player(Tfmx *t) {
    int i;
    memset(t, 0, sizeof *t);
    for (i = 0; i < 4; i++) t->chan[i].paulaChannel = i;
    t->volume = 0x40;
    t->patternSkip = 6;
    stop_song(t, 1);
    set_int_freq(t, PAL_CIA_VAL);
}

int tfmx_load(u8 *music, u32 music_len, s8 *samples, u32 samples_len) {
    const u8 *h = music;
    u32 off_pat, off_mac;
    int i;
    if (music_len < 0x200 || memcmp(h, "TFMX-SONG ", 10)) return 0;
    header_flags = be16(h + 10);
    for (i = 0; i < 32; i++) {
        subsong[i].start = be16(h + 0x100 + i * 2);
        subsong[i].end = be16(h + 0x140 + i * 2);
        subsong[i].tempo = be16(h + 0x180 + i * 2);
    }
    trackstep_offset = be32(h + 0x1D0);
    if (trackstep_offset == 0) {            /* unpacked file */
        trackstep_offset = 0x600 + 0x200;
        off_pat = 0x200 + 0x200;
        off_mac = 0x400 + 0x200;
    } else {
        off_pat = be32(h + 0x1D4);
        off_mac = be32(h + 0x1D8);
    }
    for (i = 0; i < 128; i++) pattern_offset[i] = be32(h + off_pat + i * 4);
    sfx_table_offset = be32(h + 0x1D0) ? 0x200 : pattern_offset[127];
    for (i = 0; i < 128; i++) macro_offset[i] = be32(h + off_mac + i * 4);
    mdat = music;
    mdat_len = music_len;
    smpl = samples;
    smpl_len = samples_len;
    smpl[0] = smpl[1] = smpl[2] = smpl[3] = 0;
    init_player(&tfmx_music);
    init_player(&tfmx_sfx);
    return 1;
}

const s8 *tfmx_samples(void) { return smpl; }
u32 tfmx_samples_len(void) { return smpl_len; }

void tfmx_do_song(Tfmx *t, int song) {
    u16 tempo, cia;
    stop_song(t, 0);
    if (!mdat) return;
    t->loopCount = -1;
    t->startInd = t->posInd = subsong[song].start;
    t->stopInd = subsong[song].end;
    t->song = song;
    tempo = subsong[song].tempo;
    if (tempo >= 0x10) {
        cia = (u16)(CIA_BASE_INTERVAL / tempo);
        t->patternSkip = 0;
    } else {
        cia = (header_flags & 2) ? PAL_CIA_VAL : NTSC_CIA_VAL;
        t->patternSkip = tempo;
    }
    set_int_freq(t, cia);
    t->patternCount = 0;
    if (track_run(t, 0)) t->playing = 1;
}

void tfmx_stop_song(Tfmx *t) { stop_song(t, 1); }

int tfmx_do_sfx(Tfmx *t, int index) {
    const u8 *e;
    if (!mdat || index < 0 || index >= 128) return -1;
    e = mdat + sfx_table_offset + index * 8;
    if (e[0] == 0xFB) return -1;            /* custom patterns: unsupported (as in ScummVM) */
    {
        int chno = ((t->song >= 0) ? e[2] : e[4]) & 3, prio = e[5] & 0x7F;
        TfmxChannel *c = &t->chan[chno];
        s16 lock = c->sfxLockTime;
        if (prio >= c->customMacroPrio || lock < 0) {
            if (index != c->customMacroIndex || lock < 0 || e[5] < 0x80) {
                memcpy(c->customMacro, e, 4);
                c->customMacroValid = 1;
                c->customMacroPrio = prio;
                c->customMacroIndex = index;
                return chno;
            }
        }
    }
    return -1;
}

void tfmx_stop_macro(Tfmx *t, int ch) {
    unlock_macro_channel(&t->chan[ch & 3]);
    halt_macro(&t->chan[ch & 3]);
    paula_disable(t, ch & 3);
}

/* ------------------------------------------------------------------ portable mixer (Mac)
 * Mixes both players into 16-bit interleaved stereo at `rate` Hz. Panning as ScummVM's Paula:
 * voices 0 and 3 at 191, 1 and 2 at 63 (left gets (255-pan)/128, right pan/128). */
static s32 mixbuf[2 * 1024];

/* Paula step per output sample in 16.16: (3546895 / rate) / period, without 64-bit maths. */
static u32 paula_step(int period, int rate) {
    u32 a = 3546895u * 16u / (u32)period;    /* < 2^19 for periods >= 113 */
    return ((a << 8) / (u32)rate) << 4;
}

static void mix_player(Tfmx *t, s32 *buf, int n, int rate) {
    int v;
    for (v = 0; v < 4; v++) {
        PaulaVoice *ch = &t->voice[v];
        int pan = (v == 0 || v == 3) ? 191 : 63, i, vol = ch->volume > 64 ? 64 : ch->volume;
        int lv = vol * (255 - pan) >> 7, rv = vol * pan >> 7;
        u32 step;
        if (!ch->active || ch->period <= 0 || !ch->len) continue;
        step = paula_step(ch->period, rate);
        for (i = 0; i < n; i++) {
            int s;
            if (ch->off >= ch->len) {
                ch->off -= ch->len;
                ch->dma_count++;
                ch->data = ch->rep;
                ch->len = ch->rep_len;
                if (!ch->len) break;
                if (ch->off >= ch->len) ch->off = 0;
            }
            s = smpl[ch->data + ch->off];
            buf[i * 2] += s * lv;
            buf[i * 2 + 1] += s * rv;
            ch->frac += step;
            ch->off += ch->frac >> 16;
            ch->frac &= 0xFFFF;
        }
    }
}

void tfmx_mix(s16 *out, int n, int rate) {
    Tfmx *players[2];
    int k, i;
    players[0] = &tfmx_music;
    players[1] = &tfmx_sfx;
    while (n > 0) {
        int chunk = n > 1024 ? 1024 : n;
        for (k = 0; k < 2; k++) {
            Tfmx *t = players[k];
            if (!mdat) break;
            if (t->int_left <= 0) {
                t->int_left += (int)((u32)t->cia_interval * (u32)rate / 709379u);
                if (t->int_left <= 0) t->int_left = 1;
                tfmx_interrupt(t);
            }
            if (t->int_left < chunk) chunk = t->int_left;
        }
        memset(mixbuf, 0, chunk * 2 * sizeof(s32));
        if (mdat)
            for (k = 0; k < 2; k++) {
                if (players[k]->playing) mix_player(players[k], mixbuf, chunk, rate);
                players[k]->int_left -= chunk;
            }
        for (i = 0; i < chunk * 2; i++) {
            s32 v = mixbuf[i];
            out[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (s16)v;
        }
        out += chunk * 2;
        n -= chunk;
    }
}
