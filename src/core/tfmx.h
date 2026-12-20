#ifndef TFMX_H
#define TFMX_H

#include "types.h"

#define TFMX_PATTERNS 8

typedef struct {
    u32 data, rep;          /* sample offsets (current, repeat) */
    u32 len, rep_len;       /* bytes */
    u32 off, frac;          /* playback position (frac: 16-bit fraction) */
    s16 period;
    u8  volume, active;
    int dma_count;
} PaulaVoice;

typedef struct {
    u8  paulaChannel;
    u16 macroWait;
    u32 macroOffset, macroReturnOffset;
    u16 macroStep, macroReturnStep;
    u8  macroLoopCount, macroRun;
    s8  macroSfxRun;
    u8  customMacro[4], customMacroValid, customMacroIndex, customMacroPrio;
    u8  sfxLocked;
    s16 sfxLockTime;
    u8  keyUp, deferWait;
    u16 dmaIntCount;
    u32 sampleStart;
    u16 sampleLen, refPeriod, period;
    s8  volume;
    u8  relVol, note, prevNote;
    s16 fineTune;
    u8  portaSkip, portaCount;
    u16 portaDelta, portaValue;
    u8  envSkip, envCount, envDelta;
    s8  envEndVolume;
    u8  vibLength, vibCount;
    s16 vibValue;
    s8  vibDelta;
    u8  addBeginLength, addBeginCount;
    s32 addBeginDelta;
} TfmxChannel;

typedef struct {
    u32 offset, savedOffset;
    u16 step, savedStep;
    u8  command;
    s8  expose;
    u8  loopCount, wait;
} TfmxPattern;

typedef struct {
    TfmxChannel chan[4];
    TfmxPattern pattern[TFMX_PATTERNS];
    PaulaVoice voice[4];
    u16 startInd, stopInd, posInd;
    s16 loopCount;
    s8  song;
    u16 patternCount, patternSkip;
    s8  volume;
    u8  fadeSkip, fadeCount;
    s8  fadeEndVolume, fadeDelta;
    int tickCount;
    u16 *signal;
    u16 cia_interval;       /* CIA timer value: ticks every cia_interval / 709379 s */
    int int_left;           /* output samples until the next tick (mixer state) */
    u8  playing;
} Tfmx;

extern Tfmx tfmx_music, tfmx_sfx;

int  tfmx_load(u8 *music, u32 music_len, s8 *samples, u32 samples_len);
void tfmx_do_song(Tfmx *t, int song);
void tfmx_stop_song(Tfmx *t);
int  tfmx_do_sfx(Tfmx *t, int index);
void tfmx_stop_macro(Tfmx *t, int ch);
void tfmx_interrupt(Tfmx *t);
void tfmx_mix(s16 *buf, int n, int rate);
const s8 *tfmx_samples(void);
u32 tfmx_samples_len(void);

#endif
