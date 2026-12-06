#ifndef ME2_WAYLAND_VIEW_H
#define ME2_WAYLAND_VIEW_H
#include <SDL.h>
typedef struct WaylandView WaylandView;
WaylandView *wayland_view_open(SDL_Window *window);
void wayland_view_show(WaylandView *view, SDL_Surface *pixels, int width, int height);
void wayland_view_close(WaylandView *view);
#endif
