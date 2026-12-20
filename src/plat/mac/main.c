/* ScarmVM Mac front end (SDL2). Shows exactly what VIDC would show: pixel bytes are
 * mapped through the 16 palette registers with VIDC1's 8bpp rules.
 *
 *   scarmvm-mac [datadir]          (default ./Data; scarmvm-mi1's import.py writes out/Data)
 * Environment (for automated testing):
 *   SCARM_HEADLESS=1             no window, run as fast as possible
 *   SCARM_FRAMES=N               quit after N frames
 *   SCARM_SHOTS=f1,f2,...        save frameNNNNN.png at these frames into $SCARM_SHOTDIR (default shots)
 *   SCARM_TRACE=1                trace every opcode
 *   SCARM_KEYS=f:code,...        inject a key (ASCII, or 315+ for F1...) at frame f
 *   SCARM_LOAD=slot              load saved game <slot> (from <datadir>/Saves) at the first frame
 *   SCARM_SAVE=f:slot,...        save the game into <slot> at frame f (no menu)
 *   SCARM_FX=f:effect            at frame f, set the room-change effects as oldRoomEffect would
 *                                (e.g. 257 = iris out and in, -32383 = instant)
 *   SCARM_CLICKS=f:x:y[:b],...   at frame f move to (x, y) and press buttons b (default 1 = select,
 *                                0 = just move, 2 = adjust)
 */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "../../core/scumm.h"
#include "../../core/tfmx.h"

static const char *datadir = "Data";
static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static int headless, max_frames = -1, frame_no;
static int shots[64], nshots;
static struct { int frame, x, y, b; } clicks[64];
static struct { int frame, key, used; } keys[64];
static int nkeys;
static int fx_frame = -1, fx_value, load_slot;
static struct { int frame, slot; } saves[16];
static int nsaves;
static int nclicks;
static u32 fake_ms;

/* ------------------------------------------------------------------ files and memory */
static FILE *open_data(const char *name) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", datadir, name);
    return fopen(path, "rb");
}

int plat_file_size(const char *name) {
    FILE *f = open_data(name);
    long n;
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fclose(f);
    return (int)n;
}

int plat_read(const char *name, int offset, void *buf, int len) {
    FILE *f = open_data(name);
    size_t n;
    if (!f) return -1;
    fseek(f, offset, SEEK_SET);
    n = fread(buf, 1, len, f);
    fclose(f);
    return (int)n;
}

#include <sys/stat.h>
int plat_write(const char *name, const void *buf, int len) {
    char path[512], *slash;
    FILE *f;
    snprintf(path, sizeof path, "%s/%s", datadir, name);
    for (slash = strchr(path + strlen(datadir) + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
        *slash = 0; mkdir(path, 0755); *slash = '/';
    }
    f = fopen(path, "wb");
    if (!f) return 0;
    fwrite(buf, 1, len, f);
    fclose(f);
    return 1;
}

void *plat_alloc(int size) { return calloc(1, size > 0 ? size : 1); }
void plat_free(void *p) { free(p); }

/* ------------------------------------------------------------------ time */
u32 plat_millis(void) { return headless ? fake_ms : SDL_GetTicks(); }

/* Headless audio capture (SCARM_WAV=file.wav): render audio in step with game time. */
static FILE *wav;
static u32 wav_samples, wav_ms;
#define WAV_RATE 22050
static void le32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void wav_header(void) {
    u8 h[44];
    u32 data = wav_samples * 4;
    memcpy(h, "RIFF", 4); le32(h + 4, 36 + data);
    memcpy(h + 8, "WAVEfmt ", 8);
    le32(h + 16, 16); h[20] = 1; h[21] = 0; h[22] = 2; h[23] = 0;
    le32(h + 24, WAV_RATE); le32(h + 28, WAV_RATE * 4);
    h[32] = 4; h[33] = 0; h[34] = 16; h[35] = 0;
    memcpy(h + 36, "data", 4); le32(h + 40, data);
    fseek(wav, 0, SEEK_SET);
    fwrite(h, 1, 44, wav);
    fseek(wav, 0, SEEK_END);
}
/* Headless runs always render audio (so TFMX signals advance as they would when playing),
 * writing it out only when capturing. */
static void wav_advance(u32 to_ms) {
    static s16 buf[2 * 4096];
    while ((s32)(to_ms - wav_ms) > 0) {
        u32 step = to_ms - wav_ms > 100 ? 100 : to_ms - wav_ms;
        int n = step * WAV_RATE / 1000;
        tfmx_mix(buf, n, WAV_RATE);
        if (wav) { fwrite(buf, 4, n, wav); wav_samples += n; }
        wav_ms += step;
    }
}

void plat_sleep_until(u32 ms) {
    if (headless) { if ((s32)(ms - fake_ms) > 0) { wav_advance(ms); fake_ms = ms; } return; }
    while ((s32)(ms - SDL_GetTicks()) > 0) SDL_Delay(1);
}

/* ------------------------------------------------------------------ input */
static int mouse_x = 160, mouse_y = 100, buttons;

void plat_poll(PlatInput *in) {
    SDL_Event e;
    int i;
    memset(in, 0, sizeof *in);
    if (!headless) {
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT: in->quit = 1; break;
            case SDL_MOUSEMOTION: mouse_x = e.motion.x / 3; mouse_y = e.motion.y / 3; break;
            case SDL_MOUSEBUTTONDOWN:
                if (e.button.button == SDL_BUTTON_LEFT) buttons |= BTN_SELECT;
                if (e.button.button == SDL_BUTTON_RIGHT) buttons |= BTN_ADJUST;
                break;
            case SDL_MOUSEBUTTONUP:
                if (e.button.button == SDL_BUTTON_LEFT) buttons &= ~BTN_SELECT;
                if (e.button.button == SDL_BUTTON_RIGHT) buttons &= ~BTN_ADJUST;
                break;
            case SDL_KEYDOWN: {
                int k = e.key.keysym.sym;
                if (k == SDLK_ESCAPE) in->key = 27;
                else if (k >= SDLK_F1 && k <= SDLK_F12) in->key = 315 + (k - SDLK_F1);
                else if (k == SDLK_RETURN) in->key = 13;
                else if (k >= 32 && k < 127) in->key = k;
                break;
            }
            }
        }
    } else {
        buttons = 0;
        for (i = 0; i < nkeys; i++)
            if (keys[i].frame == frame_no && !keys[i].used) { in->key = keys[i].key; keys[i].used = 1; break; }
        if (load_slot && frame_no >= 1) {
            fprintf(stderr, "harness: load slot %d: %s\n", load_slot, load_game(load_slot) ? "ok" : "FAILED");
            load_slot = 0;
        }
        for (i = 0; i < nsaves; i++)
            if (saves[i].frame == frame_no)
                fprintf(stderr, "harness: save slot %d at frame %d: %s\n", saves[i].slot, frame_no,
                        save_game(saves[i].slot) ? "ok" : "FAILED");
        if (fx_frame == frame_no) { g.switch_effect = fx_value & 0xFF; g.switch_effect2 = (fx_value >> 8) & 0xFF; fx_frame = -1; }
        for (i = 0; i < nclicks; i++)
            if (clicks[i].frame == frame_no) { mouse_x = clicks[i].x; mouse_y = clicks[i].y; buttons = clicks[i].b; }
    }
    if (mouse_x > 319) mouse_x = 319;
    if (mouse_y > 199) mouse_y = 199;
    in->mouse_x = mouse_x;
    in->mouse_y = mouse_y;
    in->buttons = buttons;
}

/* ------------------------------------------------------------------ video */
static u32 vidc_rgb(int byte, const u8 *regs) {
    const u8 *r = regs + (byte & 15) * 3;
    int R = (r[0] >> 4) & 7, G = (r[1] >> 4) & 3, B = (r[2] >> 4) & 7;
    if (byte & 0x10) R |= 8;
    if (byte & 0x20) G |= 4;
    if (byte & 0x40) G |= 8;
    if (byte & 0x80) B |= 8;
    return 0xFF000000u | (R * 17) << 16 | (G * 17) << 8 | (B * 17);
}

static void put32(unsigned char *p, u32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

static void png_chunk(FILE *f, const char *type, const unsigned char *d, u32 n) {
    unsigned char h[8];
    u32 crc = crc32(0, (const Bytef *)type, 4);
    put32(h, n); memcpy(h + 4, type, 4); fwrite(h, 1, 8, f);
    if (n) { fwrite(d, 1, n, f); crc = crc32(crc, d, n); }
    put32(h, crc); fwrite(h, 1, 4, f);
}

static void save_png(const u8 *fb, const u8 *regs, int n) {
    static unsigned char raw[200 * (320 * 3 + 1)], z[200 * (320 * 3 + 1) + 1024];
    unsigned char ihdr[13];
    uLongf zl = sizeof z;
    char path[128];
    FILE *f;
    int x, y;
    for (y = 0; y < 200; y++) {
        raw[y * 961] = 0;
        for (x = 0; x < 320; x++) {
            u32 c = vidc_rgb(fb[y * 320 + x], regs);
            raw[y * 961 + 1 + x * 3] = c >> 16;
            raw[y * 961 + 2 + x * 3] = c >> 8;
            raw[y * 961 + 3 + x * 3] = c;
        }
    }
    compress2(z, &zl, raw, sizeof raw, 6);
    { const char *d = getenv("SCARM_SHOTDIR"); if (!d) d = "shots"; mkdir(d, 0755);
      snprintf(path, sizeof path, "%s/frame%05d.png", d, n); }
    f = fopen(path, "wb");
    if (!f) return;
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    put32(ihdr, 320); put32(ihdr + 4, 200); ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = ihdr[11] = ihdr[12] = 0;
    png_chunk(f, "IHDR", ihdr, 13);
    png_chunk(f, "IDAT", z, zl);
    png_chunk(f, "IEND", 0, 0);
    fclose(f);
}

void plat_present(const u8 *fb, const u8 *regs) {
    int i;
    for (i = 0; i < nshots; i++)
        if (shots[i] == frame_no) save_png(fb, regs, frame_no);
    if (!headless) {
        static u32 pix[320 * 200];
        for (i = 0; i < 320 * 200; i++) pix[i] = vidc_rgb(fb[i], regs);
        SDL_UpdateTexture(tex, 0, pix, 320 * 4);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, 0, 0);
        SDL_RenderPresent(ren);
    }
    frame_no++;
    if (max_frames >= 0 && frame_no >= max_frames) g.quit = 1;
}

void plat_frame_start(void) {}

/* ------------------------------------------------------------------ audio */
static SDL_AudioDeviceID audio_dev;
#define AUDIO_RATE 44100

static void audio_cb(void *u, Uint8 *stream, int len) {
    (void)u;
    tfmx_mix((s16 *)stream, len / 4, AUDIO_RATE);
}

void plat_audio_start(void) {
    SDL_AudioSpec want, have;
    if (headless || getenv("SCARM_MUTE")) return;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return;
    memset(&want, 0, sizeof want);
    want.freq = AUDIO_RATE; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024;
    want.callback = audio_cb;
    audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (audio_dev) SDL_PauseAudioDevice(audio_dev, 0);
}
void plat_audio_lock(void) { if (audio_dev) SDL_LockAudioDevice(audio_dev); }
void plat_audio_unlock(void) { if (audio_dev) SDL_UnlockAudioDevice(audio_dev); }

/* ------------------------------------------------------------------ debug */
void plat_log(const char *s) { fprintf(stderr, "%s\n", s); }
void plat_fatal(const char *s) { fprintf(stderr, "FATAL: %s (frame %d)\n", s, frame_no); exit(1); }

int main(int argc, char **argv) {
    const char *e;
    if (argc > 1) datadir = argv[1];
    headless = getenv("SCARM_HEADLESS") != NULL;
    if ((e = getenv("SCARM_FRAMES"))) max_frames = atoi(e);
    if ((e = getenv("SCARM_TRACE"))) g.trace = 1;
    g.dump_on_exit = headless || getenv("SCARM_DUMP") != NULL;
    if ((e = getenv("SCARM_SHOTS")))
        for (; *e && nshots < 64; ) { shots[nshots++] = atoi(e); while (*e && *e != ',') e++; if (*e) e++; }
    if ((e = getenv("SCARM_CLICKS")))
        while (*e && nclicks < 64) {
            clicks[nclicks].b = BTN_SELECT;
            sscanf(e, "%d:%d:%d:%d", &clicks[nclicks].frame, &clicks[nclicks].x, &clicks[nclicks].y, &clicks[nclicks].b);
            nclicks++;
            while (*e && *e != ',') e++;
            if (*e) e++;
        }
    if ((e = getenv("SCARM_LOAD"))) load_slot = atoi(e);
    if ((e = getenv("SCARM_SAVE")))
        for (; *e && nsaves < 16; ) {
            saves[nsaves].frame = atoi(e); while (*e && *e != ':') e++; if (*e) e++;
            saves[nsaves++].slot = atoi(e); while (*e && *e != ',') e++; if (*e) e++;
        }
    if ((e = getenv("SCARM_FX"))) { fx_frame = atoi(e); if ((e = strchr(e, ':'))) fx_value = atoi(e + 1); }
    if ((e = getenv("SCARM_KEYS")))
        while (*e && nkeys < 64) {
            sscanf(e, "%d:%d", &keys[nkeys].frame, &keys[nkeys].key);
            nkeys++;
            while (*e && *e != ',') e++;
            if (*e) e++;
        }
    if (!headless) {
        if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
        win = SDL_CreateWindow("ScarmVM", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 960, 600, 0);
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC);
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
        tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 320, 200);
    }
    if (headless && (e = getenv("SCARM_WAV"))) {
        wav = fopen(e, "wb");
        if (wav) { u8 z[44] = { 0 }; fwrite(z, 1, 44, wav); }
    }
    scumm_main();
    if (wav) { wav_header(); fclose(wav); }
    return 0;
}
