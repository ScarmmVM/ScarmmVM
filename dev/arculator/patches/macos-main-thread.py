#!/usr/bin/env python3
"""Patch Arculator so that on macOS all SDL window work runs on the main thread
(and, for debugging, ARC_VIDCLOG=1 logs VIDC timing register writes to stderr).

The emulation thread only runs the machine and copies finished frames into a
staging buffer; a 10 ms dispatch timer on the main queue pumps SDL events,
handles resize/fullscreen/title, and uploads + presents frames.
Usage: macos-main-thread.py <arculator/src>
"""
import sys, os, re

src = sys.argv[1]

def load(name):
    with open(os.path.join(src, name), 'rb') as f:
        return f.read().decode('latin-1').replace('\r\n', '\n')

def save(name, text):
    with open(os.path.join(src, name), 'wb') as f:
        f.write(text.replace('\n', '\r\n').encode('latin-1'))

def sub1(text, old, new, what):
    if text.count(old) != 1:
        sys.exit(f'patch failed ({what}): expected 1 match, found {text.count(old)}')
    return text.replace(old, new)

# ---------------------------------------------------------------- video_sdl2.h
h = load('video_sdl2.h')
if 'video_renderer_main_tick' not in h:
    h += 'void video_renderer_main_tick(void);\n'
    save('video_sdl2.h', h)

# ---------------------------------------------------------------- video_sdl2.c
v = load('video_sdl2.c')
if 'stage_mutex' not in v:
    v = sub1(v, 'int selected_video_renderer;\n',
'''int selected_video_renderer;

#ifdef __APPLE__
/*macOS: SDL/AppKit calls must happen on the main thread. The emulation thread
  writes frames here; video_renderer_main_tick() uploads and presents them.*/
static uint32_t stage[2048 * 2048];
static SDL_mutex *stage_mutex = NULL;
static int stage_dirty, stage_x0, stage_y0, stage_x1, stage_y1;
static int pend_present, pend_x, pend_y, pend_w, pend_h, pend_dblscan;
#endif
''', 'stage globals')
    v = sub1(v, '\trpclog("video_renderer_init()\\n");\n',
'''\trpclog("video_renderer_init()\\n");
#ifdef __APPLE__
\tif (!stage_mutex)
\t\tstage_mutex = SDL_CreateMutex();
#endif
''', 'mutex init')
    # Use a local rect in update so the emulation thread never touches the
    # texture_rect that present uses (identical behaviour on other platforms).
    v = sub1(v, 'void video_renderer_update(BITMAP *src, int src_x, int src_y, int dest_x, int dest_y, int w, int h)\n{\n',
'''void video_renderer_update(BITMAP *src, int src_x, int src_y, int dest_x, int dest_y, int w, int h)
{
\tSDL_Rect texture_rect;
''', 'update local rect')
    v = sub1(v, '\tSDL_UpdateTexture(texture, &texture_rect, &((uint32_t *)src->dat)[src_y * src->w + src_x], src->w * 4);\n}',
'''#ifdef __APPLE__
\t{
\t\tint y;
\t\tSDL_LockMutex(stage_mutex);
\t\tfor (y = 0; y < texture_rect.h; y++)
\t\t\tmemcpy(&stage[(texture_rect.y + y) * 2048 + texture_rect.x],
\t\t\t       &((uint32_t *)src->dat)[(src_y + y) * src->w + src_x],
\t\t\t       texture_rect.w * 4);
\t\tif (!stage_dirty)
\t\t{
\t\t\tstage_x0 = texture_rect.x; stage_y0 = texture_rect.y;
\t\t\tstage_x1 = texture_rect.x + texture_rect.w; stage_y1 = texture_rect.y + texture_rect.h;
\t\t\tstage_dirty = 1;
\t\t}
\t\telse
\t\t{
\t\t\tif (texture_rect.x < stage_x0) stage_x0 = texture_rect.x;
\t\t\tif (texture_rect.y < stage_y0) stage_y0 = texture_rect.y;
\t\t\tif (texture_rect.x + texture_rect.w > stage_x1) stage_x1 = texture_rect.x + texture_rect.w;
\t\t\tif (texture_rect.y + texture_rect.h > stage_y1) stage_y1 = texture_rect.y + texture_rect.h;
\t\t}
\t\tSDL_UnlockMutex(stage_mutex);
\t}
#else
\tSDL_UpdateTexture(texture, &texture_rect, &((uint32_t *)src->dat)[src_y * src->w + src_x], src->w * 4);
#endif
}''', 'update copy')
    v = sub1(v, 'void video_renderer_present(int src_x, int src_y, int src_w, int src_h, int dblscan)\n{',
'''#ifdef __APPLE__
static void video_renderer_do_present(int src_x, int src_y, int src_w, int src_h, int dblscan);

void video_renderer_present(int src_x, int src_y, int src_w, int src_h, int dblscan)
{
\tSDL_LockMutex(stage_mutex);
\tpend_x = src_x; pend_y = src_y; pend_w = src_w; pend_h = src_h; pend_dblscan = dblscan;
\tpend_present = 1;
\tSDL_UnlockMutex(stage_mutex);
}

/*Main thread only: upload any new frame data and present it.*/
void video_renderer_main_tick(void)
{
\tint present, x, y, w, h, dbl;

\tif (!renderer || !texture || !stage_mutex)
\t\treturn;
\tSDL_LockMutex(stage_mutex);
\tif (stage_dirty)
\t{
\t\tSDL_Rect r = { stage_x0, stage_y0, stage_x1 - stage_x0, stage_y1 - stage_y0 };
\t\tSDL_UpdateTexture(texture, &r, &stage[r.y * 2048 + r.x], 2048 * 4);
\t\tstage_dirty = 0;
\t}
\tpresent = pend_present;
\tx = pend_x; y = pend_y; w = pend_w; h = pend_h; dbl = pend_dblscan;
\tpend_present = 0;
\tSDL_UnlockMutex(stage_mutex);
\tif (present)
\t\tvideo_renderer_do_present(x, y, w, h, dbl);
}

static void video_renderer_do_present(int src_x, int src_y, int src_w, int src_h, int dblscan)
#else
void video_renderer_present(int src_x, int src_y, int src_w, int src_h, int dblscan)
#endif
{''', 'present split')
    v = sub1(v, '#include <stdio.h>\n', '#include <stdio.h>\n#include <string.h>\n', 'string.h')
    save('video_sdl2.c', v)

# ---------------------------------------------------------------- wx-sdl2.c
w = load('wx-sdl2.c')
if 'frontend_tick' not in w:
    start = w.index('static int arc_main_thread(void *p)\n')
    end = w.index('void arc_pause_main_thread()\n')
    old = w[start:end]
    i_fe = old.index('\t\tSDL_Event e;\n')
    i_emu = old.index('\t\t// Run for 10 ms of processor time\n')
    i_mips = old.index('\t\tif (updatemips)\n')
    i_end = old.index('\t}\n\trpclog("SHUTTING DOWN\\n");')
    i_timing = old.index('\t\tLOG_EVENT_LOOP("event loop\\n");\n')

    def dedent(block):
        return ''.join(l[1:] if l.startswith('\t') else l for l in block.splitlines(True))

    timing = dedent(old[i_timing:i_fe])   # gettimeofday / updateins
    frontend = dedent(old[i_fe:i_emu]) + dedent(old[i_mips:i_end])
    emu = dedent(old[i_emu:i_mips])

    new = '''static struct timeval tp;
static time_t last_seconds = 0;

/*Window, input and title handling. Runs on the emulation thread except on
  macOS, where it runs on the main thread from a dispatch timer.*/
static void frontend_tick(void)
{
''' + frontend + '''#ifdef __APPLE__
	video_renderer_main_tick();
#endif
}

/*Emulate ~10 ms, then sleep to keep real-time pace.*/
static void emu_tick(void)
{
''' + timing + emu + '''}

static void arc_frontend_init(void)
{
	rpclog("Arculator startup\\n");

	arc_init();

	if (!video_renderer_init(NULL))
	{
		fatal("Video renderer init failed");
	}
	input_init();

	arc_update_menu();
	last_seconds = 0;
}

static void arc_frontend_close(void)
{
	rpclog("SHUTTING DOWN\\n");

	arc_close();

	input_close();

	video_renderer_close();

	SDL_DestroyWindow(sdl_main_window);
}

static int arc_main_thread(void *p)
{
#ifndef __APPLE__
	arc_frontend_init();
#endif
	while (!quited)
	{
#ifndef __APPLE__
		frontend_tick();
#endif
		emu_tick();
	}
#ifndef __APPLE__
	arc_frontend_close();
#endif
	return 0;
}

#ifdef __APPLE__
#include <dispatch/dispatch.h>
static dispatch_source_t frontend_timer = NULL;

static void frontend_timer_fire(void *ctx)
{
	if (!quited)
		frontend_tick();
}
#endif

static SDL_Thread *main_thread;
void arc_start_main_thread(void *wx_window, void *wx_menu)
{
	quited = 0;
	pause_main_thread = 0;
	main_thread_mutex = SDL_CreateMutex();
#ifdef __APPLE__
	/*Called on the main thread: set up the window here, then let the
	  emulation thread run the machine only.*/
	arc_frontend_init();
	frontend_timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
	dispatch_source_set_timer(frontend_timer, dispatch_time(DISPATCH_TIME_NOW, 0), 10 * NSEC_PER_MSEC, 1 * NSEC_PER_MSEC);
	dispatch_set_context(frontend_timer, NULL);
	dispatch_source_set_event_handler_f(frontend_timer, frontend_timer_fire);
	dispatch_resume(frontend_timer);
#endif
	main_thread = SDL_CreateThread(arc_main_thread, "Main Thread", (void *)NULL);
}

void arc_stop_main_thread()
{
	quited = 1;
	SDL_WaitThread(main_thread, NULL);
#ifdef __APPLE__
	if (frontend_timer)
	{
		dispatch_source_cancel(frontend_timer);
		dispatch_release(frontend_timer);
		frontend_timer = NULL;
	}
	arc_frontend_close();
#endif
	SDL_DestroyMutex(main_thread_mutex);
	main_thread_mutex = NULL;
}

'''
    w = w[:start] + new + w[end:]
    save('wx-sdl2.c', w)

# ---------------------------------------------------------------- input bridge
# Keyboard/relative-mouse input reaches SDL via the NSEvent monitor in
# mac-events.m. On macOS only drain SDL's queue, never pump it.
w = load('wx-sdl2.c')
if 'mac_events_install' not in w:
    w = sub1(w, '\twhile (SDL_PollEvent(&e) != 0)\n',
             '#ifdef __APPLE__\n'
             '\twhile (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT) > 0)\n'
             '#else\n'
             '\twhile (SDL_PollEvent(&e) != 0)\n'
             '#endif\n', 'peep events')
    w = sub1(w, '\tinput_init();\n\n\tarc_update_menu();\n\tlast_seconds = 0;\n',
             '\tinput_init();\n'
             '#ifdef __APPLE__\n'
             '\tmac_events_install(sdl_main_window);\n'
             '#endif\n\n'
             '\tarc_update_menu();\n\tlast_seconds = 0;\n', 'install monitor')
    w = sub1(w, '\tvideo_renderer_close();\n\n\tSDL_DestroyWindow(sdl_main_window);\n}\n',
             '\tvideo_renderer_close();\n\n'
             '#ifdef __APPLE__\n'
             '\tmac_events_remove();\n'
             '#endif\n'
             '\tSDL_DestroyWindow(sdl_main_window);\n}\n', 'remove monitor')
    w = sub1(w, '#include "video_sdl2.h"\n',
             '#include "video_sdl2.h"\n'
             '#ifdef __APPLE__\n'
             'void mac_events_install(void *sdl_window);\n'
             'void mac_events_remove(void);\n'
             '#endif\n', 'prototypes')
    save('wx-sdl2.c', w)

# ---------------------------------------------------------------- control socket hooks
# Injected input for patches/arcctl.c: keys and buttons are ORed in; mouse
# motion is queued and handed out at most 63 mickeys per poll (the keyboard
# protocol limit), so large moves are not truncated.
i = load('input_sdl2.c')
if 'arcctl_key' not in i:
    i = sub1(i, 'int mouse[3];\n',
             'int mouse[3];\n\n'
             'volatile int arcctl_key[512];\n'
             'volatile int arcctl_buttons;\n'
             'static int arcctl_mx, arcctl_my;\n'
             'static SDL_SpinLock arcctl_lock;\n\n'
             'void arcctl_add_mickeys(int dx, int dy)\n{\n'
             '\tSDL_AtomicLock(&arcctl_lock);\n'
             '\tarcctl_mx += dx;\n\tarcctl_my += dy;\n'
             '\tSDL_AtomicUnlock(&arcctl_lock);\n}\n\n'
             'int arcctl_mickeys_pending(void)\n{\n'
             '\tint p;\n'
             '\tSDL_AtomicLock(&arcctl_lock);\n'
             '\tp = arcctl_mx || arcctl_my;\n'
             '\tSDL_AtomicUnlock(&arcctl_lock);\n'
             '\treturn p;\n}\n\n'
             'static int arcctl_take(int *v)\n{\n'
             '\tint t = *v;\n'
             '\tif (t > 63) t = 63;\n\tif (t < -63) t = -63;\n'
             '\t*v -= t;\n\treturn t;\n}\n', 'arcctl globals')
    i = sub1(i, '\t*x = mouse_x;\n\t*y = mouse_y;\n\tmouse_x = mouse_y = 0;\n',
             '\t*x = mouse_x;\n\t*y = mouse_y;\n\tmouse_x = mouse_y = 0;\n'
             '\tSDL_AtomicLock(&arcctl_lock);\n'
             '\t*x += arcctl_take(&arcctl_mx);\n'
             '\t*y += arcctl_take(&arcctl_my);\n'
             '\tSDL_AtomicUnlock(&arcctl_lock);\n', 'arcctl mickeys')
    i = sub1(i, '\treturn mouse_buttons;\n', '\treturn mouse_buttons | arcctl_buttons;\n', 'arcctl buttons')
    i = sub1(i, '\t\tkey[c] = state[c];\n', '\t\tkey[c] = state[c] | arcctl_key[c];\n', 'arcctl keys')
    save('input_sdl2.c', i)

v = load('video_sdl2.c')
if 'video_renderer_grab' not in v:
    v = sub1(v, 'static int pend_present, pend_x, pend_y, pend_w, pend_h, pend_dblscan;\n',
             'static int pend_present, pend_x, pend_y, pend_w, pend_h, pend_dblscan;\n'
             'static int last_x, last_y, last_w, last_h;\n\n'
             '/*Copy the most recently presented frame (ARGB) for screenshots.*/\n'
             'int video_renderer_grab(uint32_t *dst, int max_pixels, int *w, int *h)\n{\n'
             '\tint y;\n'
             '\tif (!stage_mutex)\n\t\treturn 0;\n'
             '\tSDL_LockMutex(stage_mutex);\n'
             '\t*w = last_w; *h = last_h;\n'
             '\tif (last_w <= 0 || last_h <= 0 || last_w * last_h > max_pixels ||\n'
             '\t    last_x < 0 || last_y < 0 || last_x + last_w > 2048 || last_y + last_h > 2048)\n'
             '\t{\n\t\tSDL_UnlockMutex(stage_mutex);\n\t\treturn 0;\n\t}\n'
             '\tfor (y = 0; y < last_h; y++)\n'
             '\t\tmemcpy(&dst[y * last_w], &stage[(last_y + y) * 2048 + last_x], last_w * 4);\n'
             '\tSDL_UnlockMutex(stage_mutex);\n'
             '\treturn 1;\n}\n', 'grab')
    v = sub1(v, '\tpend_present = 1;\n',
             '\tpend_present = 1;\n'
             '\tlast_x = src_x; last_y = src_y; last_w = src_w; last_h = src_h;\n', 'record last frame')
    save('video_sdl2.c', v)

w = load('wx-sdl2.c')
if 'arcctl_start' not in w:
    w = sub1(w, 'void mac_events_install(void *sdl_window);\nvoid mac_events_remove(void);\n',
             'void mac_events_install(void *sdl_window);\nvoid mac_events_remove(void);\n'
             'void arcctl_start(const char *path);\nvoid arcctl_stop(void);\n'
             'void append_filename(char *dest, const char *s1, const char *s2, int size);\n', 'arcctl prototypes')
    w = sub1(w, '\tmac_events_install(sdl_main_window);\n#endif\n',
             '\tmac_events_install(sdl_main_window);\n'
             '\t{\n'
             '\t\tchar sock[512];\n'
             '\t\tappend_filename(sock, exname, "arculator.sock", 511);\n'
             '\t\tarcctl_start(sock);\n'
             '\t}\n'
             '#endif\n', 'arcctl start')
    w = sub1(w, '\trpclog("SHUTTING DOWN\\n");\n',
             '\trpclog("SHUTTING DOWN\\n");\n'
             '#ifdef __APPLE__\n'
             '\tarcctl_stop();\n'
             '#endif\n', 'arcctl stop')
    save('wx-sdl2.c', w)

# ---------------------------------------------------------------- vidc.c
# Debugging aid: with ARC_VIDCLOG set, print every VIDC control/timing register write
# (not palette writes) to stderr. Used to learn RISC OS's own mode timings.
c = load('vidc.c')
if 'ARC_VIDCLOG' not in c:
    c = sub1(c, '''	RGB r;
	int c,d;
	LOG_VIDC_REGISTERS("Write VIDC''', '''	RGB r;
	int c,d;
	static int vlog = -1;
	if (vlog < 0) vlog = getenv("ARC_VIDCLOG") != NULL;
	if (vlog && (v >> 24) >= 0x80) fprintf(stderr, "VIDC %08X\\n", v);
	LOG_VIDC_REGISTERS("Write VIDC''', 'vidc log')
    if '#include <stdlib.h>' not in c:
        c = '#include <stdlib.h>\n' + c
    save('vidc.c', c)

# ---------------------------------------------------------------- sound_sdl2.c
# Recording (arcctl "record"): every buffer of emulated sound also goes to arcctl_audio(),
# after the gain and before the "far enough ahead" check that may drop a buffer.
a = load('sound_sdl2.c')
if 'arcctl_audio' not in a:
    a = sub1(a, '''	if (SDL_GetQueuedAudioSize(audio_device) > MAX_QUEUED_SIZE)
		return;

	for (int i = 0; i < 2400*2; i++)''', '''	for (int i = 0; i < 2400*2; i++)''', 'sound: move the drop check')
    a = sub1(a, '''	SDL_QueueAudio(audio_device, buf, 2400*4);
}

void sound_givebufferdd''', '''	{
		extern void arcctl_audio(const int16_t *buf, int samples);
		arcctl_audio(buf, 2400);
	}
	if (SDL_GetQueuedAudioSize(audio_device) > MAX_QUEUED_SIZE)
		return;
	SDL_QueueAudio(audio_device, buf, 2400*4);
}

void sound_givebufferdd''', 'sound: recording tap')
    save('sound_sdl2.c', a)

# ---------------------------------------------------------------- arm.c
# The ScarmmVM watch (src/core/watch.h): SWI ArcEm chunk + 0x30 with R0 = the game's watch
# descriptor. Handled here, like HostFS: arcctl copies the listed memory regions at this
# instant and the SWI returns at once with V clear, so the emulated ARM spends no time on it.
m = load('arm.c')
if 'arcctl_watch' not in m:
    m = sub1(m, '''	if ((opcode & 0xdffff) == ARCEM_SWI_HOSTFS)
	{''', '''	if ((opcode & 0xdffff) == ARCEM_SWI_CHUNK + 0x30)
	{
		extern void arcctl_watch(uint32_t desc);
		arcctl_watch(armregs[0]);
		armregs[15] &= ~VFLAG;
	}
	else if ((opcode & 0xdffff) == ARCEM_SWI_HOSTFS)
	{''', 'arm: watch SWI')
    save('arm.c', m)

print('patched')
