/* macOS input bridge for Arculator (scarm local patch).
 *
 * On macOS the wxWidgets event loop owns the main thread and dequeues almost
 * every NSEvent before SDL's pump sees it. SDL only processes keyboard and
 * relative-mouse input in its own pump (Cocoa_DispatchEvent), so keys were lost.
 *
 * This installs a local NSEvent monitor that hands events for the emulator
 * window to SDL's Cocoa handlers. The frontend no longer pumps SDL itself on
 * macOS (it only drains SDL's queue), so nothing is handled twice.
 */
#import <Cocoa/Cocoa.h>
#include <SDL.h>
#include <SDL_syswm.h>

typedef struct SDL_VideoDevice SDL_VideoDevice;
extern SDL_VideoDevice *SDL_GetVideoDevice(void);
extern void Cocoa_HandleKeyEvent(SDL_VideoDevice *_this, NSEvent *event);
extern void Cocoa_HandleMouseEvent(SDL_VideoDevice *_this, NSEvent *event);

static id monitor = nil;
static NSWindow *sdl_nswindow = nil;

void mac_events_install(void *sdl_window)
{
	SDL_SysWMinfo info;

	SDL_VERSION(&info.version);
	if (!SDL_GetWindowWMInfo((SDL_Window *)sdl_window, &info) || info.subsystem != SDL_SYSWM_COCOA)
		return;
	sdl_nswindow = info.info.cocoa.window;

	NSEventMask mask = NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged |
	                   NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp |
	                   NSEventMaskRightMouseDown | NSEventMaskRightMouseUp |
	                   NSEventMaskOtherMouseDown | NSEventMaskOtherMouseUp |
	                   NSEventMaskLeftMouseDragged | NSEventMaskRightMouseDragged |
	                   NSEventMaskOtherMouseDragged | NSEventMaskMouseMoved | NSEventMaskScrollWheel;

	monitor = [NSEvent addLocalMonitorForEventsMatchingMask:mask handler:^NSEvent *(NSEvent *event) {
		SDL_VideoDevice *dev = SDL_GetVideoDevice();

		if (!dev || !sdl_nswindow)
			return event;
		/*Only the emulator window's input goes to SDL; config dialogs etc.
		  keep working normally.*/
		if ([event window] != sdl_nswindow && [NSApp keyWindow] != sdl_nswindow)
			return event;

		switch ([event type])
		{
			case NSEventTypeKeyDown:
			case NSEventTypeKeyUp:
			case NSEventTypeFlagsChanged:
			Cocoa_HandleKeyEvent(dev, event);
			/*Swallow keys so they go to RISC OS rather than triggering
			  menu shortcuts or the system beep.*/
			return nil;

			default:
			Cocoa_HandleMouseEvent(dev, event);
			return event;
		}
	}];
}

void mac_events_remove(void)
{
	if (monitor)
	{
		[NSEvent removeMonitor:monitor];
		monitor = nil;
	}
	sdl_nswindow = nil;
}
