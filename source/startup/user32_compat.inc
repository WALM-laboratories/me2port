/* Included by the adapted hle_exe.c to share its guest windows and screen geometry. */
#include "compat_guest.h"
#define ME2_PRIMARY_MONITOR 0x00010001u /* same handle as D3D9 GetAdapterMonitor */

static void u_MonitorFromWindow(CPU* c) {
    uint32_t hwnd = ARG(0), fallback = ARG(1);
    if (hwnd == HWND_DESKTOP_ || fallback == 1 || fallback == 2) { RET(ME2_PRIMARY_MONITOR); return; }
    unsigned width, height;
    screen_size(&width, &height);
    pthread_mutex_lock(&g_wmx);
    Win* w = win_get(hwnd);
    int intersects = w && w->w > 0 && w->h > 0 && (int64_t)w->x < width && (int64_t)w->y < height &&
        (int64_t)w->x + w->w > 0 && (int64_t)w->y + w->h > 0;
    pthread_mutex_unlock(&g_wmx);
    RET(intersects ? ME2_PRIMARY_MONITOR : 0);
}

static void u_GetMonitorInfoW(CPU* c) {
    uint32_t p = ARG(1);
    if (ARG(0) != ME2_PRIMARY_MONITOR) { SETERR(6); RET(0); return; }
    if (!p || rd32(p) != 40) { SETERR(87); RET(0); return; }
    unsigned width, height;
    screen_size(&width, &height);
    /* One virtual monitor, with no guest taskbar, so rcWork is the full rectangle. */
    for (uint32_t off = 4; off <= 20; off += 16) {
        wr32(p + off, 0); wr32(p + off + 4, 0);
        wr32(p + off + 8, width); wr32(p + off + 12, height);
    }
    wr32(p + 36, 1); /* MONITORINFOF_PRIMARY */
    RET(1);
}

/* ME2 uses the 44-byte Win32 WINDOWPLACEMENT for a top-level normal window.
 * The virtual workspace and screen share an origin; there is no guest taskbar. */
static void u_GetWindowPlacement(CPU* c) {
    uint32_t hwnd = ARG(0), p = ARG(1);
    if (!p || rd32(p) != 44) { SETERR(87); RET(0); return; }
    pthread_mutex_lock(&g_wmx);
    Win* w = win_get(hwnd);
    if (!w) { pthread_mutex_unlock(&g_wmx); SETERR(1400); RET(0); return; }
    uint32_t x = w->x, y = w->y, right = x + w->w, bottom = y + w->h;
    pthread_mutex_unlock(&g_wmx);
    wr32(p + 4, 0); wr32(p + 8, 1); /* SW_SHOWNORMAL */
    for (uint32_t off = 12; off < 28; off += 4) wr32(p + off, UINT32_MAX);
    wr32(p + 28, x); wr32(p + 32, y); wr32(p + 36, right); wr32(p + 40, bottom);
    RET(1);
}

static void u_SetWindowPlacement(CPU* c) {
    uint32_t hwnd = ARG(0), p = ARG(1);
    if (!p || rd32(p) != 44 || rd32(p + 4) != 0 || rd32(p + 8) != 1) {
        SETERR(87); RET(0); return;
    }
    int32_t x = (int32_t)rd32(p + 28), y = (int32_t)rd32(p + 32);
    int64_t width = (int64_t)(int32_t)rd32(p + 36) - x;
    int64_t height = (int64_t)(int32_t)rd32(p + 40) - y;
    if (width <= 0 || height <= 0 || width > INT32_MAX || height > INT32_MAX) {
        SETERR(87); RET(0); return;
    }
    pthread_mutex_lock(&g_wmx);
    Win* w = win_get(hwnd);
    if (!w) { pthread_mutex_unlock(&g_wmx); SETERR(1400); RET(0); return; }
    w->x = x; w->y = y; w->w = (int32_t)width; w->h = (int32_t)height;
    w->visible = 1;
    if (!w->parent) g_active = hwnd;
    pthread_mutex_unlock(&g_wmx);
    RET(1);
}

/* Guest tokens only: no dispatch to the callback, Linux hook, or input grab.
 * These HLE entries are serialized by the normal HLE lock. */
static uint32_t g_me2_hook_tokens[16], g_me2_next_hook = 0x00c20000u;

static void u_SetWindowsHookExW(CPU* c) {
    if (ARG(0) != 13 || ARG(3) != 0) { SETERR(1428); RET(0); return; }
    if (!ARG(1)) { SETERR(1427); RET(0); return; }
    for (unsigned i = 0; i < sizeof g_me2_hook_tokens / sizeof g_me2_hook_tokens[0]; ++i) {
        if (!g_me2_hook_tokens[i]) {
            uint32_t handle = ++g_me2_next_hook;
            g_me2_hook_tokens[i] = handle;
            RET(handle); return;
        }
    }
    SETERR(8); RET(0);
}

static void u_UnhookWindowsHookEx(CPU* c) {
    uint32_t handle = ARG(0);
    for (unsigned i = 0; handle && i < sizeof g_me2_hook_tokens / sizeof g_me2_hook_tokens[0]; ++i) {
        if (g_me2_hook_tokens[i] == handle) { g_me2_hook_tokens[i] = 0; RET(1); return; }
    }
    SETERR(1404); RET(0); /* ERROR_INVALID_HOOK_HANDLE */
}

static void u_CallNextHookEx(CPU* c) { RET(0); } /* no next guest hook is executed */

/* The donor advertises ACP 1252 and stores window titles as UTF-8. */
static void u_SetWindowTextA(CPU* c) {
    static const uint16_t cp1252[] = {
        0x20ac,0x81,0x201a,0x192,0x201e,0x2026,0x2020,0x2021,
        0x2c6,0x2030,0x160,0x2039,0x152,0x8d,0x17d,0x8f,
        0x90,0x2018,0x2019,0x201c,0x201d,0x2022,0x2013,0x2014,
        0x2dc,0x2122,0x161,0x203a,0x153,0x9d,0x17e,0x178
    };
    pthread_mutex_lock(&g_wmx);
    Win* w = win_get(ARG(0));
    if (!w) { pthread_mutex_unlock(&g_wmx); SETERR(1400); RET(0); return; }
    uint32_t src = ARG(1);
    unsigned char input[sizeof w->title];
    size_t saved = 0;
    if (src) {
        /* Store only the prefix the virtual window can display, but require a
         * terminator within a bounded input scan before changing the title. */
        const uint64_t remaining = (UINT64_C(1) << 32) - src;
        const size_t limit = 32768;
        size_t scan = remaining < limit ? (size_t)remaining : limit;
        size_t j = 0;
        for (; j < scan; ++j) {
            unsigned char ch = rd8(src + (uint32_t)j);
            if (!ch) break;
            if (saved < sizeof input) input[saved++] = ch;
        }
        if (j == scan) {
            pthread_mutex_unlock(&g_wmx);
            SETERR(remaining <= limit ? 998 /* ERROR_NOACCESS */ : 87);
            RET(0); return;
        }
    }
    size_t i = 0;
    for (size_t j = 0; j < saved && i + 1 < sizeof w->title; ++j) {
        unsigned ch = input[j];
        if (ch >= 0x80 && ch < 0xa0) ch = cp1252[ch - 0x80];
        size_t n = ch < 0x80 ? 1 : ch < 0x800 ? 2 : 3;
        if (i + n >= sizeof w->title) break;
        if (n == 3) w->title[i++] = 0xe0 | (ch >> 12);
        if (n >= 2) w->title[i++] = (n == 2 ? 0xc0 : 0x80) | ((ch >> 6) & 0x3f);
        w->title[i++] = n == 1 ? ch : 0x80 | (ch & 0x3f);
    }
    w->title[i] = 0;
    pthread_mutex_unlock(&g_wmx);
    RET(1);
}

static void u_GetWindowTextW(CPU* c) {
    uint32_t dst = ARG(1), n = 0;
    int32_t cap = ARG(2);
    if (cap <= 0 || !me2_guest_span(dst, (uint64_t)cap * 2)) { SETERR(87); RET(0); return; }
    pthread_mutex_lock(&g_wmx);
    const Win* w = win_get(ARG(0));
    if (w) {
        /* The donor's wide title writer and this adapter emit BMP UTF-8. */
        const unsigned char* s = (const unsigned char*)w->title;
        while (*s && n + 1 < (uint32_t)cap) {
            unsigned ch = *s++;
            if (ch >= 0x80) {
                unsigned extra = ch >= 0xc2 && ch < 0xe0 ? 1 : ch >= 0xe0 && ch < 0xf0 ? 2 : 0;
                ch = extra ? ch & (extra == 1 ? 0x1f : 0x0f) : 0xfffd;
                while (extra--) {
                    if ((*s & 0xc0) != 0x80) { ch = 0xfffd; break; }
                    ch = (ch << 6) | (*s++ & 0x3f);
                }
            }
            wr16(dst + 2 * n++, ch);
        }
        wr16(dst + 2 * n, 0);
    } else SETERR(1400);
    pthread_mutex_unlock(&g_wmx);
    RET(n);
}

#define ME2_ARROW_CURSOR 0x00c10010u /* donor's virtual arrow */
static void u_LoadCursorA(CPU* c) {
    if (!ARG(0) && ARG(1) == 32512) { RET(ME2_ARROW_CURSOR); return; }
    SETERR(1814); RET(0); /* no other cursor images available to the virtual UI */
}

static void u_LoadCursorW(CPU* c) {
    if (!ARG(0) && ARG(1) == 32512) { RET(ME2_ARROW_CURSOR); return; }
    u_LoadRes(c); /* retain the existing donor behavior for pre-existing W callers */
}

static void u_GetCursorInfo(CPU* c) {
    uint32_t p = ARG(0);
    if (!me2_guest_span(p, 20) || rd32(p) != 20) { SETERR(87); RET(0); return; }
    pthread_mutex_lock(&g_wmx);
    unsigned w, h; screen_size(&w, &h);
    wr32(p + 4, cursor_visible() ? 1 : 0);
    wr32(p + 8, g_cursor_null ? 0 : ME2_ARROW_CURSOR);
    wr32(p + 12, g_curx < 0 ? w / 2 : (uint32_t)g_curx);
    wr32(p + 16, g_cury < 0 ? h / 2 : (uint32_t)g_cury);
    pthread_mutex_unlock(&g_wmx);
    RET(1);
}

/* Queue lifetime follows guest threads. Lock order: thread registry -> UI. */
extern unsigned me2_post_live_thread(uint32_t tid, uint32_t msg, uint32_t wp, uint32_t lp);
unsigned me2_queue_thread_message(uint32_t tid, uint32_t msg, uint32_t wp, uint32_t lp) {
    pthread_mutex_lock(&g_wmx);
    unsigned error = g_mq_head - g_mq_tail >= MQ ? 1816 : 0;
    if (!error) {
        mq_push(0, msg, wp, lp);
        g_mq[(g_mq_head - 1) % MQ].tid = tid;
    }
    pthread_mutex_unlock(&g_wmx);
    return error;
}

void me2_drop_thread_messages(uint32_t tid) {
    pthread_mutex_lock(&g_wmx);
    unsigned out = g_mq_tail;
    for (unsigned i = g_mq_tail; i != g_mq_head; ++i)
        if (g_mq[i % MQ].tid != tid) g_mq[out++ % MQ] = g_mq[i % MQ];
    g_mq_head = out;
    pthread_mutex_unlock(&g_wmx);
}

static void u_PostThreadMessageW(CPU* c) {
    unsigned error = me2_post_live_thread(ARG(0), ARG(1), ARG(2), ARG(3));
    if (error) SETERR(error);
    RET(!error);
}
