/* Arculator control socket (scarm local patch).
 *
 * Listens on a Unix socket next to the arculator binary ("arculator.sock") and
 * accepts one command per line, replying "ok" or "err <reason>":
 *
 *   key <name>             press and release a key (SDL scancode name, e.g. Return, F12, "Left Ctrl")
 *   keydown <name> / keyup <name>
 *   combo <name>+<name>   e.g. "combo Left Ctrl+F12": press in order, hold, release in reverse
 *   type <text>            type ASCII text; "\n" in the text means Return
 *   mouserel <dx> <dy>     relative mouse move in mickeys (+y = down)
 *   mouse <x> <y>          move the pointer to framebuffer pixel (x, y), top-left origin
 *   click [select|menu|adjust]   (default select)
 *   button <select|menu|adjust> <down|up>
 *   screenshot <file.png>  save the current emulated display
 *   reset                  hard reset the machine
 *   regs                   print the CPU registers and keyboard link state to stderr (debugging)
 *   disc <drive> <path>    insert a floppy image (0-3); eject <drive> removes it
 *   wait <ms>
 *   calib <kx> <ky>        set mickeys per framebuffer pixel used by "mouse"
 *   mousemove <dx> <dy>    like mouserel, but returns at once (for smooth glides)
 *   record start <file.mp4>   record the emulated screen and sound until "record stop":
 *                          video at 30 fps clocked by the emulated sound (so the two stay in
 *                          step), encoded by ffmpeg; the sound is muxed in at the stop
 *   record stop | record status
 *   watch                  the game's last watch snapshot (src/core/watch.h): "ok <seq> <hex>",
 *                          every region in descriptor order, copied at the frame's SWI;
 *                          "ok 0" before the first one
 *   peek <addr> <len>      read emulated memory at a logical address (hex in, hex out:
 *                          "ok <hex>"); read twice until two copies agree, so a block the
 *                          ARM is half-way through writing isn't returned
 */
#include <SDL.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <zlib.h>

/* Provided by the patched input_sdl2.c / video_sdl2.c / wx-sdl2.c */
extern volatile int arcctl_key[512];
extern volatile int arcctl_buttons;
extern void arcctl_add_mickeys(int dx, int dy);
extern int arcctl_mickeys_pending(void);
extern int video_renderer_grab(uint32_t *dst, int max_pixels, int *w, int *h);
extern void arc_do_reset(void);
extern void arc_disc_change(int drive, char *fn);
extern void arc_disc_eject(int drive);

static int listen_fd = -1;
static pthread_t thread;
static volatile int running;
static char sock_path[512];
/* Mickeys per framebuffer pixel; measured in the A3020 desktop mode 12 (640x256). */
static double calib_x = 2.0 / 3.0, calib_y = 4.0 / 3.0;

static void msleep(int ms) { usleep(ms * 1000); }

/* Arculator's logical memory map: 4 KB pages; memstat 0 = unmapped. */
extern uint8_t *mempoint[0x4000];
extern uint8_t memstat[0x4000];

static char *reply_data;          /* set by a command that returns data ("ok <data>") */

/* ------------------------------------------------------------------ recording
 * sound_givebuffer() (patched) hands every 50 ms of emulated sound to arcctl_audio(): it goes
 * to <file>.pcm, and the video is brought up to 30 frames for each second of sound so far by
 * copying the current screen into a queue. A writer thread pipes the queue to ffmpeg. */
#define REC_W 640
#define REC_H 480
#define REC_FPS 30
#define REC_RATE 48000
#define REC_QUEUE 90
static pthread_mutex_t rec_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t rec_cond = PTHREAD_COND_INITIALIZER;
static volatile int rec_on;
static FILE *rec_pcm, *rec_ff;
static char rec_path[512];
static uint8_t *rec_q[REC_QUEUE];
static int rec_head, rec_tail, rec_count, rec_dropped;
static uint64_t rec_samples, rec_frames;
static pthread_t rec_thread;
static uint32_t *rec_grab;

static void *rec_writer(void *arg)
{
	(void)arg;
	for (;;)
	{
		uint8_t *f;
		pthread_mutex_lock(&rec_lock);
		while (rec_count == 0 && rec_on)
			pthread_cond_wait(&rec_cond, &rec_lock);
		if (rec_count == 0 && !rec_on) { pthread_mutex_unlock(&rec_lock); break; }
		f = rec_q[rec_tail];
		pthread_mutex_unlock(&rec_lock);
		fwrite(f, REC_W * REC_H * 4, 1, rec_ff);
		pthread_mutex_lock(&rec_lock);
		rec_tail = (rec_tail + 1) % REC_QUEUE; rec_count--;
		pthread_mutex_unlock(&rec_lock);
	}
	return NULL;
}

/* The current screen, scaled (nearest) into REC_W x REC_H, onto the queue. */
static void rec_frame(void)
{
	static uint32_t last[REC_W * REC_H];
	int w = 0, h = 0, x, y;
	uint8_t *dst;
	if (video_renderer_grab(rec_grab, 2048 * 2048, &w, &h) && w > 0 && h > 0)
		for (y = 0; y < REC_H; y++)
			for (x = 0; x < REC_W; x++)
				last[y * REC_W + x] = rec_grab[(y * h / REC_H) * w + x * w / REC_W];
	pthread_mutex_lock(&rec_lock);
	if (rec_count == REC_QUEUE) { rec_dropped++; pthread_mutex_unlock(&rec_lock); return; }
	dst = rec_q[rec_head];
	pthread_mutex_unlock(&rec_lock);
	memcpy(dst, last, sizeof last);
	pthread_mutex_lock(&rec_lock);
	rec_head = (rec_head + 1) % REC_QUEUE; rec_count++;
	pthread_cond_signal(&rec_cond);
	pthread_mutex_unlock(&rec_lock);
	rec_frames++;
}

void arcctl_audio(const int16_t *buf, int samples)      /* stereo pairs */
{
	if (!rec_on) return;
	fwrite(buf, 4, samples, rec_pcm);
	rec_samples += samples;
	while (rec_frames < rec_samples * REC_FPS / REC_RATE)
		rec_frame();
}

static const char *record(const char *args)
{
	static char status[200];
	char sub[16], path[480];
	if (!args || sscanf(args, "%15s", sub) != 1) return "usage: record start file.mp4 | stop | status";
	if (!strcmp(sub, "status"))
	{
		snprintf(status, sizeof status, "%s frames %llu sound %.1fs queued %d dropped %d", rec_on ? "recording" : "idle",
		         (unsigned long long)rec_frames, rec_samples / (double)REC_RATE, rec_count, rec_dropped);
		reply_data = status;
		return NULL;
	}
	if (!strcmp(sub, "start"))
	{
		char cmd[1400];
		int i;
		if (rec_on) return "already recording";
		if (sscanf(args, "%15s %479[^\n]", sub, path) != 2) return "usage: record start file.mp4";
		snprintf(rec_path, sizeof rec_path, "%s", path);
		snprintf(cmd, sizeof cmd, "%s.pcm", rec_path);
		if (!(rec_pcm = fopen(cmd, "wb"))) return "cannot write the sound file";
		/* 2x nearest neighbour keeps the pixels sharp; then up to 1440x1080 for YouTube */
		snprintf(cmd, sizeof cmd, "/opt/homebrew/bin/ffmpeg -loglevel error -y -f rawvideo -pix_fmt bgr0 "
		         "-s %dx%d -framerate %d -i - -vf scale=1280:960:flags=neighbor,scale=1440:1080:flags=bicubic "
		         "-c:v libx264 -preset veryfast -crf 16 -pix_fmt yuv420p '%s.video.mp4' 2>'%s.ffmpeg.log'",
		         REC_W, REC_H, REC_FPS, rec_path, rec_path);
		if (!(rec_ff = popen(cmd, "w"))) { fclose(rec_pcm); return "cannot start ffmpeg"; }
		if (!rec_grab) rec_grab = malloc(2048 * 2048 * 4);
		for (i = 0; i < REC_QUEUE; i++) if (!rec_q[i]) rec_q[i] = malloc(REC_W * REC_H * 4);
		rec_head = rec_tail = rec_count = rec_dropped = 0;
		rec_samples = rec_frames = 0;
		rec_on = 1;
		pthread_create(&rec_thread, NULL, rec_writer, NULL);
		return NULL;
	}
	if (!strcmp(sub, "stop"))
	{
		char cmd[1600];
		if (!rec_on) return "not recording";
		rec_on = 0;
		pthread_mutex_lock(&rec_lock); pthread_cond_signal(&rec_cond); pthread_mutex_unlock(&rec_lock);
		pthread_join(rec_thread, NULL);
		pclose(rec_ff);
		fclose(rec_pcm);
		snprintf(cmd, sizeof cmd, "/opt/homebrew/bin/ffmpeg -loglevel error -y -i '%s.video.mp4' -f s16le -ar %d -ac 2 "
		         "-i '%s.pcm' -c:v copy -c:a aac -b:a 192k -shortest '%s' 2>>'%s.ffmpeg.log'",
		         rec_path, REC_RATE, rec_path, rec_path, rec_path);
		if (system(cmd) != 0) return "mux failed (the .video.mp4 and .pcm files are kept)";
		return NULL;
	}
	return "usage: record start file.mp4 | stop | status";
}

static int peek_once(uint32_t addr, int len, uint8_t *out)
{
	int i;
	for (i = 0; i < len; i++)
	{
		uint32_t a = addr + i, c = (a >> 12) & 0x3FFF;
		if (!memstat[c]) return -1;
		out[i] = mempoint[c][a];
	}
	return 0;
}

static const char *peek(const char *args)
{
	static uint8_t a[65536], b[65536];
	static char hex[2 * 65536 + 1];
	unsigned addr, len;
	int i, tries;
	if (!args || sscanf(args, "%x %u", &addr, &len) != 2 || len == 0 || len > sizeof a) return "usage: peek hexaddr len";
	for (tries = 0; tries < 20; tries++)
	{
		if (peek_once(addr, len, a) || peek_once(addr, len, b)) return "unmapped";
		if (!memcmp(a, b, len)) break;
		usleep(2000);
	}
	for (i = 0; i < (int)len; i++)
	{
		static const char *d = "0123456789abcdef";
		hex[2 * i] = d[a[i] >> 4]; hex[2 * i + 1] = d[a[i] & 15];
	}
	hex[2 * len] = 0;
	reply_data = hex;
	return NULL;
}

/* ------------------------------------------------------------------ watch
 * The game calls SWI ArcEm+0x30 once a frame with R0 = its watch descriptor; arm.c (patched)
 * calls arcctl_watch() on the emulation thread, so the copy is one instant of the machine. */
static pthread_mutex_t watch_mutex = PTHREAD_MUTEX_INITIALIZER;
static uint8_t watch_buf[262144];
static uint32_t watch_len, watch_seq;

static int rd32(uint32_t a, uint32_t *v)
{
	uint8_t b[4];
	if (peek_once(a, 4, b)) return -1;
	*v = b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24;
	return 0;
}

void arcctl_watch(uint32_t desc)
{
	uint32_t n, regions, i, len = 0, addr, size;
	static uint8_t tmp[sizeof watch_buf];
	if (rd32(desc + 8, &n) || rd32(desc + 16, &regions) || n > 256) return;
	for (i = 0; i < n; i++)
	{
		if (rd32(regions + 12 * i + 4, &addr) || rd32(regions + 12 * i + 8, &size)) return;
		if (len + size > sizeof tmp || peek_once(addr, size, tmp + len)) return;
		len += size;
	}
	pthread_mutex_lock(&watch_mutex);
	memcpy(watch_buf, tmp, len);
	watch_len = len;
	watch_seq++;
	pthread_mutex_unlock(&watch_mutex);
}

static const char *watch(void)
{
	static char out[16 + 2 * sizeof watch_buf];
	static const char *d = "0123456789abcdef";
	uint32_t i;
	char *o;
	pthread_mutex_lock(&watch_mutex);
	o = out + sprintf(out, "%u ", watch_seq);
	for (i = 0; i < watch_len; i++) { *o++ = d[watch_buf[i] >> 4]; *o++ = d[watch_buf[i] & 15]; }
	*o = 0;
	pthread_mutex_unlock(&watch_mutex);
	reply_data = out;
	return NULL;
}

/* Wait for the emulated keyboard controller to consume queued mouse motion. */
static void drain_mouse(void)
{
	int i;
	for (i = 0; i < 400 && arcctl_mickeys_pending(); i++)
		msleep(5);
	msleep(30);
}

static void press(SDL_Scancode sc, int down)
{
	arcctl_key[sc] = down;
	msleep(down ? 50 : 40);
}

static void key_tap(SDL_Scancode sc)
{
	press(sc, 1);
	press(sc, 0);
}

/* US-layout ASCII -> scancode (+shift). The Archimedes keyboard is close to US. */
static SDL_Scancode ascii_to_sc(int c, int *shift)
{
	static const char *unshifted = "`1234567890-=[]\\;',./";
	static const char *shifted   = "~!@#$%^&*()_+{}|:\"<>?";
	static const SDL_Scancode codes[] = {
		SDL_SCANCODE_GRAVE, SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4,
		SDL_SCANCODE_5, SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9,
		SDL_SCANCODE_0, SDL_SCANCODE_MINUS, SDL_SCANCODE_EQUALS, SDL_SCANCODE_LEFTBRACKET,
		SDL_SCANCODE_RIGHTBRACKET, SDL_SCANCODE_BACKSLASH, SDL_SCANCODE_SEMICOLON,
		SDL_SCANCODE_APOSTROPHE, SDL_SCANCODE_COMMA, SDL_SCANCODE_PERIOD, SDL_SCANCODE_SLASH
	};
	const char *p;

	*shift = 0;
	if (c >= 'a' && c <= 'z') return SDL_SCANCODE_A + (c - 'a');
	if (c >= 'A' && c <= 'Z') { *shift = 1; return SDL_SCANCODE_A + (c - 'A'); }
	if (c == ' ') return SDL_SCANCODE_SPACE;
	if (c == '\n') return SDL_SCANCODE_RETURN;
	if (c == '\t') return SDL_SCANCODE_TAB;
	if ((p = strchr(unshifted, c)) && c) return codes[p - unshifted];
	if ((p = strchr(shifted, c)) && c) { *shift = 1; return codes[p - shifted]; }
	return SDL_SCANCODE_UNKNOWN;
}

static int type_text(const char *s)
{
	for (; *s; s++)
	{
		int c = *s, shift;
		SDL_Scancode sc;

		if (c == '\\' && s[1] == 'n') { c = '\n'; s++; }
		sc = ascii_to_sc(c, &shift);
		if (sc == SDL_SCANCODE_UNKNOWN)
			return -1;
		if (shift) press(SDL_SCANCODE_LSHIFT, 1);
		key_tap(sc);
		if (shift) press(SDL_SCANCODE_LSHIFT, 0);
	}
	return 0;
}

static int button_mask(const char *name)
{
	if (!name || !*name || !strcmp(name, "select")) return 1;
	if (!strcmp(name, "adjust")) return 2;
	if (!strcmp(name, "menu")) return 4;
	return 0;
}

static void put32(unsigned char *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

static void png_chunk(FILE *f, const char *type, const unsigned char *data, uint32_t len)
{
	unsigned char hdr[8];
	uint32_t crc = crc32(0, (const Bytef *)type, 4);

	put32(hdr, len);
	memcpy(hdr + 4, type, 4);
	fwrite(hdr, 1, 8, f);
	if (len)
	{
		fwrite(data, 1, len, f);
		crc = crc32(crc, data, len);
	}
	put32(hdr, crc);
	fwrite(hdr, 1, 4, f);
}

static int screenshot(const char *path)
{
	static const int max = 2048 * 2048;
	uint32_t *pix = malloc(max * 4);
	unsigned char *raw, *z;
	uLongf zlen;
	int w, h, x, y;
	FILE *f;

	if (!pix) return -1;
	if (!video_renderer_grab(pix, max, &w, &h) || w <= 0 || h <= 0) { free(pix); return -1; }

	raw = malloc((size_t)(w * 3 + 1) * h);
	zlen = compressBound((w * 3 + 1) * h);
	z = malloc(zlen);
	for (y = 0; y < h; y++)
	{
		unsigned char *row = raw + (size_t)y * (w * 3 + 1);
		row[0] = 0;
		for (x = 0; x < w; x++)
		{
			uint32_t p = pix[y * w + x];
			row[1 + x * 3] = p >> 16;
			row[2 + x * 3] = p >> 8;
			row[3 + x * 3] = p;
		}
	}
	compress2(z, &zlen, raw, (w * 3 + 1) * h, 6);

	f = fopen(path, "wb");
	if (f)
	{
		unsigned char ihdr[13];
		fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
		put32(ihdr, w); put32(ihdr + 4, h);
		ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = ihdr[11] = ihdr[12] = 0;
		png_chunk(f, "IHDR", ihdr, 13);
		png_chunk(f, "IDAT", z, zlen);
		png_chunk(f, "IEND", NULL, 0);
		fclose(f);
	}
	free(pix); free(raw); free(z);
	return f ? 0 : -1;
}

/* Execute one command line; returns NULL on success or an error string. */
static const char *do_command(char *line)
{
	char *cmd = strtok(line, " ");
	char *rest = cmd ? strtok(NULL, "") : NULL;

	if (!cmd) return NULL;
	if (!strcmp(cmd, "key") || !strcmp(cmd, "keydown") || !strcmp(cmd, "keyup"))
	{
		SDL_Scancode sc = rest ? SDL_GetScancodeFromName(rest) : SDL_SCANCODE_UNKNOWN;
		if (sc == SDL_SCANCODE_UNKNOWN) return "unknown key name";
		if (!strcmp(cmd, "key")) key_tap(sc);
		else press(sc, !strcmp(cmd, "keydown"));
		return NULL;
	}
	if (!strcmp(cmd, "combo"))
	{
		/*combo Left Ctrl+F12: press in order, hold, release in reverse.
		  Longer holds than "key" so the OS reliably sees the modifier.*/
		SDL_Scancode sc[8];
		int n = 0, k;
		char *part, *save = NULL;

		for (part = rest ? strtok_r(rest, "+", &save) : NULL; part && n < 8; part = strtok_r(NULL, "+", &save))
		{
			while (*part == ' ') part++;
			if ((sc[n] = SDL_GetScancodeFromName(part)) == SDL_SCANCODE_UNKNOWN)
				return "unknown key name in combo";
			n++;
		}
		if (!n) return "usage: combo Key+Key";
		for (k = 0; k < n; k++) { arcctl_key[sc[k]] = 1; msleep(100); }
		msleep(100);
		for (k = n - 1; k >= 0; k--) { arcctl_key[sc[k]] = 0; msleep(60); }
		return NULL;
	}
	if (!strcmp(cmd, "type"))
		return (rest && type_text(rest) == 0) ? NULL : "cannot type that character";
	if (!strcmp(cmd, "mouserel"))
	{
		int dx, dy;
		if (!rest || sscanf(rest, "%d %d", &dx, &dy) != 2) return "usage: mouserel dx dy";
		arcctl_add_mickeys(dx, dy);
		drain_mouse();
		return NULL;
	}
	if (!strcmp(cmd, "mousemove"))
	{
		int dx, dy;
		if (!rest || sscanf(rest, "%d %d", &dx, &dy) != 2) return "usage: mousemove dx dy";
		arcctl_add_mickeys(dx, dy);
		return NULL;
	}
	if (!strcmp(cmd, "watch"))
		return watch();
	if (!strcmp(cmd, "peek"))
		return peek(rest);
	if (!strcmp(cmd, "record"))
		return record(rest);
	if (!strcmp(cmd, "mouse"))
	{
		int x, y;
		if (!rest || sscanf(rest, "%d %d", &x, &y) != 2) return "usage: mouse x y";
		arcctl_add_mickeys(-4000, -4000); /* pin to top-left corner */
		drain_mouse();
		arcctl_add_mickeys((int)(x * calib_x + 0.5), (int)(y * calib_y + 0.5));
		drain_mouse();
		return NULL;
	}
	if (!strcmp(cmd, "calib"))
		return (rest && sscanf(rest, "%lf %lf", &calib_x, &calib_y) == 2) ? NULL : "usage: calib kx ky";
	if (!strcmp(cmd, "click"))
	{
		int m = button_mask(rest);
		if (!m) return "unknown button";
		arcctl_buttons |= m; msleep(80);
		arcctl_buttons &= ~m; msleep(80);
		return NULL;
	}
	if (!strcmp(cmd, "button"))
	{
		char name[16], state[8];
		int m;
		if (!rest || sscanf(rest, "%15s %7s", name, state) != 2 || !(m = button_mask(name))) return "usage: button select|menu|adjust down|up";
		if (!strcmp(state, "down")) arcctl_buttons |= m; else arcctl_buttons &= ~m;
		msleep(80);
		return NULL;
	}
	if (!strcmp(cmd, "screenshot"))
		return (rest && screenshot(rest) == 0) ? NULL : "screenshot failed";
	if (!strcmp(cmd, "disc"))
	{
		int drive;
		char fn[512];
		if (!rest || sscanf(rest, "%d %511[^\n]", &drive, fn) != 2 || drive < 0 || drive > 3) return "usage: disc drive path";
		if (access(fn, R_OK) != 0) return "no such file";
		arc_disc_change(drive, fn);
		return NULL;
	}
	if (!strcmp(cmd, "eject"))
	{
		int drive = rest ? atoi(rest) : 0;
		if (drive < 0 || drive > 3) return "bad drive";
		arc_disc_eject(drive);
		return NULL;
	}
	if (!strcmp(cmd, "reset"))
	{
		arc_do_reset();
		return NULL;
	}
	if (!strcmp(cmd, "regs"))		/* debugging: CPU registers to stderr */
	{
		extern uint32_t armregs[16];
		int i;
		extern int keystat, keyena, mouseena;
		for (i = 0; i < 16; i++) fprintf(stderr, "r%d=%08X%s", i, armregs[i], i == 15 ? "\n" : " ");
		fprintf(stderr, "kbd keystat=%02X keyena=%d mouseena=%d\n", keystat, keyena, mouseena);
		return NULL;
	}
	if (!strcmp(cmd, "wait"))
	{
		msleep(rest ? atoi(rest) : 0);
		return NULL;
	}
	return "unknown command";
}

static void serve(int fd)
{
	char buf[4096];
	size_t used = 0;
	ssize_t n;

	while (running && (n = read(fd, buf + used, sizeof(buf) - 1 - used)) > 0)
	{
		char *nl;
		used += n;
		buf[used] = 0;
		while ((nl = strchr(buf, '\n')))
		{
			const char *err;
			char reply[300];

			*nl = 0;
			if (nl > buf && nl[-1] == '\r') nl[-1] = 0;
			reply_data = NULL;
			err = do_command(buf);
			if (!err && reply_data)
			{
				write(fd, "ok ", 3);
				write(fd, reply_data, strlen(reply_data));
				write(fd, "\n", 1);
			}
			else
			{
				snprintf(reply, sizeof(reply), err ? "err %s\n" : "ok\n", err);
				write(fd, reply, strlen(reply));
			}
			used -= (nl + 1 - buf);
			memmove(buf, nl + 1, used + 1);
		}
		if (used >= sizeof(buf) - 1)
			used = 0; /* overlong line: drop it */
	}
}

static void *server_thread(void *p)
{
	while (running)
	{
		int fd = accept(listen_fd, NULL, NULL);
		if (fd < 0)
		{
			if (errno == EINTR) continue;
			break;
		}
		if (!running)
		{
			close(fd);
			break;
		}
		serve(fd);
		close(fd);
	}
	return NULL;
}

void arcctl_start(const char *path)
{
	struct sockaddr_un addr;

	if (listen_fd >= 0 || strlen(path) >= sizeof(addr.sun_path))
		return;
	snprintf(sock_path, sizeof(sock_path), "%s", path);
	unlink(sock_path);
	listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	strcpy(addr.sun_path, sock_path);
	if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(listen_fd, 2) < 0)
	{
		perror("arcctl");
		close(listen_fd);
		listen_fd = -1;
		return;
	}
	running = 1;
	signal(SIGPIPE, SIG_IGN);	/* a client that hangs up mid-reply must not kill the emulator */
	pthread_create(&thread, NULL, server_thread, NULL);
}

void arcctl_stop(void)
{
	struct sockaddr_un addr;
	int fd;

	if (listen_fd < 0)
		return;
	running = 0;
	/*Wake a thread blocked in accept() by connecting to ourselves.*/
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	strcpy(addr.sun_path, sock_path);
	connect(fd, (struct sockaddr *)&addr, sizeof(addr));
	close(fd);
	pthread_detach(thread);
	close(listen_fd);
	listen_fd = -1;
	unlink(sock_path);
	memset((void *)arcctl_key, 0, sizeof(arcctl_key));
	arcctl_buttons = 0;
}
