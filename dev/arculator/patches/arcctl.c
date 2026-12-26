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
	if (!strcmp(cmd, "peek"))
		return peek(rest);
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
