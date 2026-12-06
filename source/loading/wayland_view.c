#define _GNU_SOURCE
#include "wayland_view.h"
#include <SDL_syswm.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

typedef struct {
    struct wl_buffer *buffer;
    SDL_Surface *pixels;
    void *mapping;
    size_t size;
    bool busy;
} Buffer;

struct WaylandView {
    struct wl_display *display;
    struct wl_surface *surface;
    struct wl_shm *shm;
    Buffer buffers[2];
};

static void release(void *data, struct wl_buffer *buffer) {
    (void)buffer;
    ((Buffer *)data)->busy=false;
}
static const struct wl_buffer_listener buffer_events={release};

static void global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
    (void)version;
    WaylandView *v=data;
    if (!v->shm && !SDL_strcmp(interface,wl_shm_interface.name))
        v->shm=wl_registry_bind(registry,name,&wl_shm_interface,1);
}
static void global_remove(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data; (void)registry; (void)name;
}
static const struct wl_registry_listener registry_events={global,global_remove};

WaylandView *wayland_view_open(SDL_Window *window) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window,&info) || info.subsystem!=SDL_SYSWM_WAYLAND) return NULL;
    WaylandView *v=calloc(1,sizeof(*v));
    if (!v) return NULL;
    v->display=info.info.wl.display;
    v->surface=info.info.wl.surface;
    struct wl_registry *registry=wl_display_get_registry(v->display);
    int ok=-1;
    if (registry) {
        wl_registry_add_listener(registry,&registry_events,v);
        ok=wl_display_roundtrip(v->display);
        wl_registry_destroy(registry);
    }
    if (ok<0 || !v->shm) {
        wayland_view_close(v);
        SDL_SetError("could not initialize Wayland shared-memory buffers");
        return NULL;
    }
    return v;
}

static void buffer_free(Buffer *b) {
    if (b->buffer) wl_buffer_destroy(b->buffer);
    SDL_FreeSurface(b->pixels);
    if (b->mapping) munmap(b->mapping,b->size);
    *b=(Buffer){0};
}

static bool buffer_open(WaylandView *v, Buffer *b, int w, int h) {
    if (w<=0 || h<=0 || w>8192 || h>8192) return false;
    size_t size=(size_t)w*h*4;
    int fd=memfd_create("me2-loading",MFD_CLOEXEC);
    if (fd<0) return false;
    void *map=ftruncate(fd,(off_t)size)==0 ? mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0) : MAP_FAILED;
    if (map!=MAP_FAILED) {
        b->mapping=map; b->size=size;
        b->pixels=SDL_CreateRGBSurfaceWithFormatFrom(map,w,h,32,w*4,SDL_PIXELFORMAT_XRGB8888);
        struct wl_shm_pool *pool=b->pixels ? wl_shm_create_pool(v->shm,fd,(int)size) : NULL;
        if (pool) {
            b->buffer=wl_shm_pool_create_buffer(pool,0,w,h,w*4,WL_SHM_FORMAT_XRGB8888);
            wl_shm_pool_destroy(pool);
        }
    }
    close(fd);
    if (!b->buffer) { buffer_free(b); return false; }
    wl_buffer_add_listener(b->buffer,&buffer_events,b);
    return true;
}

void wayland_view_show(WaylandView *v, SDL_Surface *pixels, int width, int height) {
    for (unsigned i=0;i<2;i++) {
        Buffer *b=&v->buffers[i];
        if (b->busy) continue;
        if (b->pixels && (b->pixels->w!=width || b->pixels->h!=height)) buffer_free(b);
        if (!b->buffer && !buffer_open(v,b,width,height)) return;
        if (SDL_BlitScaled(pixels,NULL,b->pixels,NULL)<0) return;
        b->busy=true;
        wl_surface_attach(v->surface,b->buffer,0,0);
        wl_surface_damage(v->surface,0,0,INT32_MAX,INT32_MAX);
        wl_surface_commit(v->surface);
        wl_display_flush(v->display);
        return;
    }
}

void wayland_view_close(WaylandView *v) {
    if (!v) return;
    /* Keep the last attached buffer visible until the game commits its first one. */
    for (unsigned i=0;i<2;i++) buffer_free(&v->buffers[i]);
    if (v->shm) wl_shm_destroy(v->shm);
    free(v);
}
