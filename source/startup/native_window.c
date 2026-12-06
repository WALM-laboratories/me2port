#include "native_window.h"
#include "me1_platform.h"
#include <SDL.h>
#include <SDL_syswm.h>
#include <X11/Xlib.h>
#include <pthread.h>
#include <stdio.h>

void me1gl_set_window(void *window);

static SDL_Window *window;
static Me1Window drawable;
static pthread_mutex_t handoff_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t handoff_ready = PTHREAD_COND_INITIALIZER;
static enum { FREE, ARMED, REQUESTED, CLOSED } handoff;
static void (*release_view)(void *);
static void *release_context;
static bool deferred_drawable;

#ifdef STARTUP_TEST
bool me2_window_test_request_pending(void) {
    pthread_mutex_lock(&handoff_lock);
    bool pending=handoff==REQUESTED;
    pthread_mutex_unlock(&handoff_lock);
    return pending;
}
#endif

SDL_Window *me2_window_sdl(void) { return window; }

void me2_window_arm_handoff(void (*release)(void *), void *context) {
    /* No guest renderer is running yet. Defer native binding until a real backbuffer arrives. */
    me1gl_set_window(NULL);
    pthread_mutex_lock(&handoff_lock);
    release_view = release;
    release_context = context;
    handoff = ARMED;
    deferred_drawable = true;
    pthread_mutex_unlock(&handoff_lock);
}

void *me2_window_take_for_present(void) {
    pthread_mutex_lock(&handoff_lock);
    bool take = deferred_drawable;
    deferred_drawable = false;
    pthread_mutex_unlock(&handoff_lock);
    return take && me2_window_acquire_for_present() ? &drawable : NULL;
}

bool me2_window_acquire_for_present(void) {
    pthread_mutex_lock(&handoff_lock);
    if (handoff == ARMED) handoff = REQUESTED;
    while (handoff == REQUESTED) pthread_cond_wait(&handoff_ready, &handoff_lock);
    bool ok = handoff == FREE;
    pthread_mutex_unlock(&handoff_lock);
    return ok;
}

static void service_handoff(bool closed) {
    pthread_mutex_lock(&handoff_lock);
    bool requested = handoff == REQUESTED;
    if (closed) {
        handoff = CLOSED;
        pthread_cond_broadcast(&handoff_ready);
    }
    pthread_mutex_unlock(&handoff_lock);
    if (!closed && requested) {
        release_view(release_context);
        pthread_mutex_lock(&handoff_lock);
        handoff = FREE;
        pthread_cond_broadcast(&handoff_ready);
        pthread_mutex_unlock(&handoff_lock);
    }
}

static void update_drawable(void) {
    int w, h;
#if SDL_VERSION_ATLEAST(2, 26, 0)
    SDL_GetWindowSizeInPixels(window, &w, &h);
#else
    SDL_GetWindowSize(window, &w, &h); /* X11 drawable coordinates are pixels */
#endif
    if (w > 0 && h > 0 && (drawable.w != w || drawable.h != h)) {
        drawable.w = w;
        drawable.h = h;
        __atomic_add_fetch(&drawable.gen, 1, __ATOMIC_RELEASE);
    }
}

static const char *window_open(bool loading) {
    if (!XInitThreads()) return "XInitThreads failed";
    const char *drivers[2] = { "wayland", "x11" };
    const char *selected = SDL_GetHint(SDL_HINT_VIDEODRIVER);
    const char *err = "no SDL video driver";
    for (int i = 0; i < (selected ? 1 : 2); i++) {
        if (SDL_VideoInit(selected ? NULL : drivers[i]) < 0) { err = SDL_GetError(); continue; }
        Uint32 flags=SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
        window = SDL_CreateWindow(loading ? "Mass Effect 2" : "Mass Effect 2 (native)",
                                  SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  loading ? 1280 : 800, loading ? 720 : 600, flags);
        if (!window) { err = SDL_GetError(); SDL_VideoQuit(); continue; }
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        if (!SDL_GetWindowWMInfo(window, &info)) { err = SDL_GetError(); SDL_DestroyWindow(window); window = NULL; SDL_VideoQuit(); continue; }
        if (info.subsystem == SDL_SYSWM_WAYLAND) {
            drawable.kind = ME1_WS_WAYLAND;
            drawable.display = info.info.wl.display;
            drawable.surface = info.info.wl.surface;
            drawable.xwindow = 0;
            update_drawable();
            me1_platform_set(drawable.kind, drawable.display, 0);
            me1gl_set_window(&drawable);
            fprintf(stderr, "[me2] native Wayland window %dx%d pixels\n", drawable.w, drawable.h);
            return NULL;
        }
        if (info.subsystem == SDL_SYSWM_X11) {
            Display *display = info.info.x11.display;
            Window xid = info.info.x11.window;
            XWindowAttributes attr;
            if (!XGetWindowAttributes(display, xid, &attr) || !attr.visual) { err = "cannot read X11 window visual"; SDL_DestroyWindow(window); window = NULL; SDL_VideoQuit(); continue; }
            drawable.kind = ME1_WS_X11;
            drawable.display = display;
            drawable.xwindow = xid;
            update_drawable();
            me1_platform_set(drawable.kind, display, XVisualIDFromVisual(attr.visual));
            me1gl_set_window(&drawable);
            fprintf(stderr, "[me2] native X11 window 0x%lx, %dx%d pixels\n", xid, drawable.w, drawable.h);
            return NULL;
        }
        err = "native window probe requires Wayland or X11";
        SDL_DestroyWindow(window); window = NULL; SDL_VideoQuit();
    }
    return err;
}

const char *me2_window_open(void) { return window_open(false); }
const char *me2_window_open_loading(void) { return window_open(true); }

int me2_window_poll(int timeout_ms) {
    SDL_Event e;
    if (SDL_WaitEventTimeout(&e, timeout_ms)) do {
        if (e.type == SDL_QUIT || (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE)) {
            service_handoff(true);
            return 1;
        }
        if (e.type == SDL_WINDOWEVENT) update_drawable();
    } while (SDL_PollEvent(&e));
    service_handoff(false);
    return 0;
}
