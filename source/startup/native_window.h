#ifndef ME2_NATIVE_WINDOW_H
#define ME2_NATIVE_WINDOW_H
#include <stdbool.h>
typedef struct SDL_Window SDL_Window;

/* Main-thread-only functions. The window stays owned until process exit. */
const char *me2_window_open(void); /* NULL on success, otherwise a diagnostic */
const char *me2_window_open_loading(void);
int me2_window_poll(int timeout_ms); /* nonzero on close */
SDL_Window *me2_window_sdl(void);
void me2_window_arm_handoff(void (*release)(void *), void *context);
bool me2_window_acquire_for_present(void);
void *me2_window_take_for_present(void);
#ifdef STARTUP_TEST
bool me2_window_test_request_pending(void);
#endif

#endif
