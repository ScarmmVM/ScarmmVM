/* ScarmmVM Mac front end (SDL2). Shows exactly what VIDC would show: pixel bytes are
 * mapped through the 16 palette registers with VIDC1's 8bpp rules.
 *
 *   scarmmvm-mac [datadir [bootcode]]          (default ./Data; scarmmvm-mi1's import.py writes out/Data)
 * Environment (for automated testing):
 *   SCARM_HEADLESS=1             no window, run as fast as possible
 *   SCARM_FRAMES=N               quit after N frames
 *   SCARM_SHOTS=f1,f2,...        save frameNNNNN.png at these frames into $SCARM_SHOTDIR (default shots)
 *   SCARM_TRACE=1                trace every opcode
 *   SCARM_KEYS=f:code,...        inject a key (ASCII, or 315+ for F1...) at frame f
 *   SCARM_BOOT=code              start the game at a test point (boot script code, e.g. 2222)
 *   SCARM_LOAD=slot              load saved game <slot> (from <datadir>/Saves) at the first frame
 *   SCARM_SAVE=f:slot,...        save the game into <slot> at frame f (no menu)
 *   SCARM_RECORD=dir             append every frame (zlib) to dir/<time>-<pid>.rec; also on if
 *                                ./recordings exists. Watch them with: scarmmvm-mac --watch dir
 *   SCARM_FX=f:effect            at frame f, set the room-change effects as oldRoomEffect would
 *                                (e.g. 257 = iris out and in, -32383 = instant)
 *   SCARM_CONTROL=1              lockstep control by a driver (dev/longplay): before each frame read
 *                                lines from stdin: "f x y buttons key" runs one frame with that input,
 *                                "save n" / "load n" save or load slot n, "q" quits. After each
 *                                poll (before the lines are read) the probe block (src/core/probe.h)
 *                                is written to stdout.
 *   SCARM_CLICKS=f:x:y[:b],...   at frame f move to (x, y) and press buttons b (default 1 = select,
 *                                0 = just move, 2 = adjust)
 */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include <dirent.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "../../core/scumm.h"
#include "../../core/tfmx.h"
#include "../../core/probe.h"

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
static int control;
static u8 last_fb[320 * 200], last_regs[48];
static void save_png_path(const u8 *fb, const u8 *regs, const char *path);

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
    if (!headless && load_slot && frame_no >= 1) {         /* SCARM_LOAD in a window too */
        fprintf(stderr, "harness: load slot %d: %s\n", load_slot, load_game(load_slot) ? "ok" : "FAILED");
        load_slot = 0;
    }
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
    } else if (control) {
        char line[256];
        /* one probe per poll (effects can present extra frames in between) */
        fwrite(&probe, sizeof probe, 1, stdout); fflush(stdout);
        for (;;) {
            int x, y, b, k, n;
            if (!fgets(line, sizeof line, stdin) || line[0] == 'q') { in->quit = 1; g.quit = 1; break; }
            if (!strncmp(line, "shot ", 5)) {
                char *nl = strchr(line, '\n'); if (nl) *nl = 0;
                save_png_path(last_fb, last_regs, line + 5);
                continue;
            }
            if (!strncmp(line, "dump", 4)) { scumm_dump_state(); continue; }
            if (sscanf(line, "trace %d", &n) == 1) { g.trace = n; continue; }
            if (sscanf(line, "save %d", &n) == 1) { fprintf(stderr, "control: save %d %s\n", n, save_game(n) ? "ok" : "FAILED"); continue; }
            if (sscanf(line, "load %d", &n) == 1) { fprintf(stderr, "control: load %d %s\n", n, load_game(n) ? "ok" : "FAILED"); continue; }
            if (sscanf(line, "f %d %d %d %d", &x, &y, &b, &k) == 4) { mouse_x = x; mouse_y = y; buttons = b; in->key = k; break; }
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
    char path[300];
    { const char *d = getenv("SCARM_SHOTDIR"); if (!d) d = "shots"; mkdir(d, 0755);
      snprintf(path, sizeof path, "%s/frame%05d.png", d, n); }
    save_png_path(fb, regs, path);
}
static void save_png_path(const u8 *fb, const u8 *regs, const char *path) {
    static unsigned char raw[200 * (320 * 3 + 1)], z[200 * (320 * 3 + 1) + 1024];
    unsigned char ihdr[13];
    uLongf zl = sizeof z;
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
    f = fopen(path, "wb");
    if (!f) return;
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    put32(ihdr, 320); put32(ihdr + 4, 200); ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = ihdr[11] = ihdr[12] = 0;
    png_chunk(f, "IHDR", ihdr, 13);
    png_chunk(f, "IDAT", z, zl);
    png_chunk(f, "IEND", 0, 0);
    fclose(f);
}

/* ------------------------------------------------------------------ recording */
static FILE *rec;

static void record_open(void) {
    const char *d = getenv("SCARM_RECORD");
    struct stat st;
    char path[512];
    if (!d && stat("recordings", &st) == 0 && S_ISDIR(st.st_mode)) d = "recordings";
    if (!d) return;
    mkdir(d, 0755);
    snprintf(path, sizeof path, "%s/%013llu-%06d.rec", d,
             (unsigned long long)time(0) * 1000ull + (unsigned long long)(clock() % 1000), (int)getpid());
    rec = fopen(path, "wb");
}

/* Each record: u32 little-endian compressed length, then zlib(320x200 pixel bytes + 48 regs). */
static void record_frame(const u8 *fb, const u8 *regs) {
    static u8 raw[64000 + 48], z[80000];
    uLongf zl = sizeof z;
    u8 hdr[4];
    memcpy(raw, fb, 64000);
    memcpy(raw + 64000, regs, 48);
    if (compress2(z, &zl, raw, sizeof raw, 1) != Z_OK) return;
    hdr[0] = zl; hdr[1] = zl >> 8; hdr[2] = zl >> 16; hdr[3] = zl >> 24;
    fwrite(hdr, 1, 4, rec);
    fwrite(z, 1, zl, rec);
    fflush(rec);
}

void plat_present(const u8 *fb, const u8 *regs) {
    int i;
    if (rec) record_frame(fb, regs);
    memcpy(last_fb, fb, sizeof last_fb); memcpy(last_regs, regs, sizeof last_regs);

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

/* ------------------------------------------------------------------ --watch: play recordings */
static int rec_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* Sorted list of *.rec names in dir; returns count (names malloc'd into out, max 4096). */
static int list_recordings(const char *dir, char **out) {
    DIR *d = opendir(dir);
    struct dirent *de;
    int n = 0;
    if (!d) return 0;
    while ((de = readdir(d)) && n < 4096) {
        size_t l = strlen(de->d_name);
        if (l > 4 && !strcmp(de->d_name + l - 4, ".rec")) out[n++] = strdup(de->d_name);
    }
    closedir(d);
    qsort(out, n, sizeof *out, rec_cmp);
    return n;
}

static int watch(const char *dir) {
    static char *names[4096];
    static u8 z[80000], raw[64000 + 48];
    static u32 pix[320 * 200];
    char cur[256] = "", path[600], title[160];
    long offset = 0;
    int speed = 1, paused = 0, frame = 0, nruns = 0, run = 0, i, have = 0;
    u32 next = 0;
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    win = SDL_CreateWindow("ScarmmVM watch", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 960, 600,
                           SDL_WINDOW_RESIZABLE);
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    SDL_RenderSetLogicalSize(ren, 320, 200);
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 320, 200);
    SDL_RaiseWindow(win);
    nruns = -1;                                               /* start with the newest run */
    fprintf(stderr, "Watching %s: Space pause, Left/Right speed, N newest run, Esc quit\n", dir);
    for (;;) {
        SDL_Event e;
        int advanced = 0;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) return 0;
            if (e.type == SDL_KEYDOWN) switch (e.key.keysym.sym) {
                case SDLK_ESCAPE: case SDLK_q: return 0;
                case SDLK_SPACE: paused = !paused; break;
                case SDLK_RIGHT: if (speed < 32) speed *= 2; break;
                case SDLK_LEFT: if (speed > 1) speed /= 2; break;
                case SDLK_END: case SDLK_n:                   /* jump to the newest run (N: Macs have no End) */
                    cur[0] = 0; offset = 0; nruns = -1; break;
                default: break;
            }
        }
        if (!paused && SDL_GetTicks() >= next) {
            int steps = speed;
            next = SDL_GetTicks() + 100;                      /* 10 game frames per second */
            while (steps-- > 0) {
                FILE *f;
                u8 hdr[4];
                u32 zl;
                if (!cur[0]) {                                /* pick the next recording */
                    int n = list_recordings(dir, names), jump_last = nruns < 0;
                    for (i = 0; i < n && !cur[0]; i++)
                        if (jump_last ? i == n - 1 : (run < i + 1)) { snprintf(cur, sizeof cur, "%s", names[i]); run = i + 1; }
                    nruns = n;
                    for (i = 0; i < n; i++) free(names[i]);
                    if (!cur[0]) break;
                    offset = 0; frame = 0;
                    fprintf(stderr, "playing run %d of %d (%s)\n", run, n, cur);
                }
                snprintf(path, sizeof path, "%s/%s", dir, cur);
                if (!(f = fopen(path, "rb"))) { cur[0] = 0; break; }
                fseek(f, offset, SEEK_SET);
                if (fread(hdr, 1, 4, f) == 4 && (zl = hdr[0] | hdr[1] << 8 | hdr[2] << 16 | (u32)hdr[3] << 24) <= sizeof z
                    && fread(z, 1, zl, f) == zl) {
                    uLongf rl = sizeof raw;
                    if (uncompress(raw, &rl, z, zl) == Z_OK) { have = 1; frame++; advanced = 1; }
                    offset += 4 + zl;
                    fclose(f);
                } else {
                    /* end of this recording: move on if a newer one exists, else wait */
                    int n = list_recordings(dir, names);
                    fclose(f);
                    if (n > run) cur[0] = 0;
                    nruns = n;
                    for (i = 0; i < n; i++) free(names[i]);
                    break;
                }
            }
        }
        if (advanced && have) {
            for (i = 0; i < 320 * 200; i++) pix[i] = vidc_rgb(raw[i], raw + 64000);
            SDL_UpdateTexture(tex, 0, pix, 320 * 4);
        }
        snprintf(title, sizeof title, "ScarmmVM watch - run %d of %d, frame %d, %dx%s  (Space pause, Left/Right speed, N newest)",
                 run, nruns < 0 ? 0 : nruns, frame, speed, paused ? " paused" : "");
        SDL_SetWindowTitle(win, title);
        SDL_RenderClear(ren);
        if (have) SDL_RenderCopy(ren, tex, 0, 0);
        SDL_RenderPresent(ren);
        SDL_Delay(5);
    }
}

int main(int argc, char **argv) {
    const char *e;
    if (argc > 2 && !strcmp(argv[1], "--watch")) return watch(argv[2]);
    if (argc > 1) datadir = argv[1];
    record_open();
    headless = getenv("SCARM_HEADLESS") != NULL;
    if (getenv("SCARM_CONTROL")) { control = headless = 1; probe_on = 1; }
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
    if ((e = getenv("SCARM_BOOT"))) scumm_boot_param = atoi(e);
    if (argc > 2) scumm_boot_param = atoi(argv[2]);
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
        win = SDL_CreateWindow("ScarmmVM", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 960, 600, 0);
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
