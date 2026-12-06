#ifndef ME2_LOADING_VIEW_H
#define ME2_LOADING_VIEW_H
#include "status.h"
#include <SDL.h>

typedef struct LoadingView LoadingView;
LoadingView *loading_view_open(SDL_Window *window, const char *wpk, const char *wav, const char *font);
void loading_view_tick(LoadingView *view, const LoadingStatus *status);
void loading_view_close(LoadingView *view);
#endif
