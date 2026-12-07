#include "native_window.h"
#include "me1_platform.h"
#include "hle.h"
#include <SDL.h>
#include <SDL_syswm.h>
#include <X11/Xlib.h>
#include <pthread.h>
#include <stdio.h>

void me1gl_set_window(void *window);
int me2_get_input_view(int ww, int wh, int *x, int *y, int *w, int *h, int *fw, int *fh);

static SDL_Window *window;
static Me1Window drawable;
static pthread_mutex_t handoff_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t handoff_ready = PTHREAD_COND_INITIALIZER;
static enum { FREE, ARMED, REQUESTED, CLOSED } handoff;
static void (*release_view)(void *);
static void *release_context;
static bool deferred_drawable;
static bool input_ready, input_focused, relative_requested, relative_active, relative_failed;
static uint32_t relative_attempt;
static bool held_keys[SDL_NUM_SCANCODES];
static unsigned held_vks[256];
static bool held_buttons[3];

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
    input_ready = false;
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
        /* Teardown can block while the loading worker exits. Discard input
           collected during that interval, keeping focus/close events queued. */
        SDL_PumpEvents();
        SDL_FlushEvents(SDL_KEYDOWN, SDL_KEYUP);
        SDL_FlushEvents(SDL_MOUSEMOTION, SDL_MOUSEWHEEL);
        input_ready = true;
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
        input_ready = !loading;
        input_focused = (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0;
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

/* Physical keys: Windows virtual keys and DirectInput scan codes from the ME1 frontend. */
static void map_key(SDL_Scancode sc, int *vk, int *dik) {
    static const unsigned char letters[] = {
        0x1e,0x30,0x2e,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,
        0x31,0x18,0x19,0x10,0x13,0x1f,0x14,0x16,0x2f,0x11,0x2d,0x15,0x2c
    };
    static const unsigned char keypad[] = {0x4f,0x50,0x51,0x4b,0x4c,0x4d,0x47,0x48,0x49,0x52};
    static const unsigned char other[SDL_NUM_SCANCODES][2] = {
        [SDL_SCANCODE_ESCAPE]={0x1b,0x01}, [SDL_SCANCODE_RETURN]={0x0d,0x1c},
        [SDL_SCANCODE_KP_ENTER]={0x0d,0x9c}, [SDL_SCANCODE_SPACE]={0x20,0x39},
        [SDL_SCANCODE_TAB]={0x09,0x0f}, [SDL_SCANCODE_BACKSPACE]={0x08,0x0e},
        [SDL_SCANCODE_DELETE]={0x2e,0xd3}, [SDL_SCANCODE_INSERT]={0x2d,0xd2},
        [SDL_SCANCODE_HOME]={0x24,0xc7}, [SDL_SCANCODE_END]={0x23,0xcf},
        [SDL_SCANCODE_PAGEUP]={0x21,0xc9}, [SDL_SCANCODE_PAGEDOWN]={0x22,0xd1},
        [SDL_SCANCODE_UP]={0x26,0xc8}, [SDL_SCANCODE_DOWN]={0x28,0xd0},
        [SDL_SCANCODE_LEFT]={0x25,0xcb}, [SDL_SCANCODE_RIGHT]={0x27,0xcd},
        [SDL_SCANCODE_LSHIFT]={0xa0,0x2a}, [SDL_SCANCODE_RSHIFT]={0xa1,0x36},
        [SDL_SCANCODE_LCTRL]={0xa2,0x1d}, [SDL_SCANCODE_RCTRL]={0xa3,0x9d},
        [SDL_SCANCODE_LALT]={0xa4,0x38}, [SDL_SCANCODE_RALT]={0xa5,0xb8},
        [SDL_SCANCODE_LGUI]={0x5b,0xdb}, [SDL_SCANCODE_RGUI]={0x5c,0xdc},
        [SDL_SCANCODE_APPLICATION]={0x5d,0xdd}, [SDL_SCANCODE_CAPSLOCK]={0x14,0x3a},
        [SDL_SCANCODE_NUMLOCKCLEAR]={0x90,0x45}, [SDL_SCANCODE_SCROLLLOCK]={0x91,0x46},
        [SDL_SCANCODE_PRINTSCREEN]={0x2c,0xb7}, [SDL_SCANCODE_PAUSE]={0x13,0xc5},
        [SDL_SCANCODE_GRAVE]={0xc0,0x29}, [SDL_SCANCODE_MINUS]={0xbd,0x0c},
        [SDL_SCANCODE_EQUALS]={0xbb,0x0d}, [SDL_SCANCODE_LEFTBRACKET]={0xdb,0x1a},
        [SDL_SCANCODE_RIGHTBRACKET]={0xdd,0x1b}, [SDL_SCANCODE_BACKSLASH]={0xdc,0x2b},
        [SDL_SCANCODE_NONUSBACKSLASH]={0xe2,0x56}, [SDL_SCANCODE_SEMICOLON]={0xba,0x27},
        [SDL_SCANCODE_APOSTROPHE]={0xde,0x28}, [SDL_SCANCODE_COMMA]={0xbc,0x33},
        [SDL_SCANCODE_PERIOD]={0xbe,0x34}, [SDL_SCANCODE_SLASH]={0xbf,0x35},
        [SDL_SCANCODE_KP_DIVIDE]={0x6f,0xb5}, [SDL_SCANCODE_KP_MULTIPLY]={0x6a,0x37},
        [SDL_SCANCODE_KP_MINUS]={0x6d,0x4a}, [SDL_SCANCODE_KP_PLUS]={0x6b,0x4e},
        [SDL_SCANCODE_KP_PERIOD]={0x6e,0x53},
    };
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) {
        *vk = 'A' + sc - SDL_SCANCODE_A;
        *dik = letters[sc - SDL_SCANCODE_A];
    } else if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_0) {
        *vk = sc == SDL_SCANCODE_0 ? '0' : '1' + sc - SDL_SCANCODE_1;
        *dik = 2 + sc - SDL_SCANCODE_1;
    } else if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) {
        *vk = 0x70 + sc - SDL_SCANCODE_F1;
        *dik = sc <= SDL_SCANCODE_F10 ? 0x3b + sc - SDL_SCANCODE_F1 : 0x57 + sc - SDL_SCANCODE_F11;
    } else if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_0) {
        *vk = sc == SDL_SCANCODE_KP_0 ? 0x60 : 0x61 + sc - SDL_SCANCODE_KP_1;
        *dik = keypad[sc - SDL_SCANCODE_KP_1];
    } else {
        *vk = other[sc][0];
        *dik = other[sc][1];
    }
}

static bool vk_transition(int vk, bool down) {
    return down ? held_vks[vk]++ == 0 : --held_vks[vk] == 0;
}

static void key_event(SDL_Scancode sc, bool down, bool repeat) {
    if ((unsigned)sc >= SDL_NUM_SCANCODES) return;
    int vk, dik;
    map_key(sc, &vk, &dik);
    if (!vk) return;
    int ch = down && (vk == 8 || vk == 9 || vk == 13 || vk == 27) ? vk : 0;
    if (repeat) {
        if (down && held_keys[sc]) hle_ui_key(vk, 0, true, ch);
        return;
    }
    if (held_keys[sc] == down) return;
    held_keys[sc] = down;
    if (vk >= 0xa0 && vk <= 0xa5) {
        int generic = 0x10 + (vk - 0xa0) / 2;
        if (vk_transition(generic, down)) hle_ui_key(generic, 0, down, 0);
    }
    if (vk_transition(vk, down)) hle_ui_key(vk, dik, down, ch);
    else hle_input_key(dik, down); /* Two physical keys may share one virtual key. */
}

static void update_mouse_mode(void) {
    int x, y, w, h;
    bool relative = input_ready && input_focused && hle_ui_cursor(&x, &y, &w, &h) == 0;
    if (relative != relative_requested) relative_failed = false;
    relative_requested = relative;
    relative_active = SDL_GetRelativeMouseMode() == SDL_TRUE;
    if (relative == relative_active) return;
    uint32_t now = SDL_GetTicks();
    if (relative_failed && now - relative_attempt < 1000) return;
    relative_attempt = now;
    bool previously_failed = relative_failed;
    relative_failed = SDL_SetRelativeMouseMode(relative ? SDL_TRUE : SDL_FALSE) != 0;
    if (relative_failed && !previously_failed)
        fprintf(stderr, "[me2] relative mouse mode: %s\n", SDL_GetError());
    relative_active = SDL_GetRelativeMouseMode() == SDL_TRUE;
}

static int frame_coord(int p, int logical, int pixels, int offset, int extent, int frame) {
    double local = (double)p * pixels / logical - offset;
    if (local <= 0) return 0;
    if (local >= extent) return frame - 1;
    return (int)(local * frame / extent);
}

static void pointer_event(int x, int y, int button) {
    int w, h, vx, vy, vw, vh, fw, fh;
    SDL_GetWindowSize(window, &w, &h);
    if (w <= 0 || h <= 0) {
        if (button) hle_ui_mouse_button(button);
        return;
    }
    int pixels_w = w, pixels_h = h;
#if SDL_VERSION_ATLEAST(2, 26, 0)
    SDL_GetWindowSizeInPixels(window, &pixels_w, &pixels_h);
#endif
    if (pixels_w > 0 && pixels_h > 0 && me2_get_input_view(pixels_w,pixels_h,&vx,&vy,&vw,&vh,&fw,&fh)) {
        x = frame_coord(x, w, pixels_w, vx, vw, fw);
        y = frame_coord(y, h, pixels_h, vy, vh, fh);
        w = fw;
        h = fh;
    }
    hle_ui_pointer(x,y,w,h,button);
}

static void button_event(const SDL_MouseButtonEvent *event) {
    int index;
    switch (event->button) {
    case SDL_BUTTON_LEFT: index = 0; break;
    case SDL_BUTTON_RIGHT: index = 1; break;
    case SDL_BUTTON_MIDDLE: index = 2; break;
    default: return;
    }
    bool down = event->type == SDL_MOUSEBUTTONDOWN;
    if (held_buttons[index] == down) return;
    held_buttons[index] = down;
    int button = index * 2 + (down ? 1 : 2);
    if (relative_active || index == 2) hle_ui_mouse_button(button);
    else pointer_event(event->x, event->y, button);
}

static void lose_input_focus(void) {
    input_focused = false;
    for (int sc = 0; sc < SDL_NUM_SCANCODES; ++sc)
        if (held_keys[sc]) key_event(sc, false, false);
    for (int i = 0; i < 3; ++i) {
        if (held_buttons[i]) hle_ui_mouse_button(i * 2 + 2);
        held_buttons[i] = false;
    }
    update_mouse_mode();
}

int me2_window_poll(int timeout_ms) {
    SDL_Event e;
    uint32_t id = SDL_GetWindowID(window);
    update_mouse_mode();
    if (SDL_WaitEventTimeout(&e, timeout_ms)) do {
        if (e.type == SDL_QUIT || (e.type == SDL_WINDOWEVENT && e.window.windowID == id &&
                                  e.window.event == SDL_WINDOWEVENT_CLOSE)) {
            lose_input_focus();
            service_handoff(true);
            return 1;
        }
        if (e.type == SDL_WINDOWEVENT && e.window.windowID == id) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                input_focused = true;
                update_mouse_mode();
            }
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) lose_input_focus();
            update_drawable();
        }
        if (!input_ready || !input_focused) continue;
        switch (e.type) {
        case SDL_KEYDOWN: case SDL_KEYUP:
            if (e.key.windowID == id) key_event(e.key.keysym.scancode, e.type == SDL_KEYDOWN, e.key.repeat != 0);
            break;
        case SDL_MOUSEMOTION:
            if (e.motion.windowID != id) break;
            if (relative_active) hle_ui_mouse_rel(e.motion.xrel, e.motion.yrel);
            else pointer_event(e.motion.x, e.motion.y, 0);
            break;
        case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP:
            if (e.button.windowID == id) button_event(&e.button);
            break;
        case SDL_MOUSEWHEEL:
            if (e.wheel.windowID == id && e.wheel.y) {
                int64_t delta = (int64_t)e.wheel.y * (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -120 : 120);
                if (delta >= INT32_MIN && delta <= INT32_MAX) hle_ui_wheel((int)delta);
            }
            break;
        }
    } while (SDL_PollEvent(&e));
    service_handoff(false);
    update_mouse_mode();
    return 0;
}
