#include "media.h"
#include "status.h"
#include "view.h"
#ifdef ME2_STARTUP
#include "child.h"
#endif
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#include "korataki.h"

typedef struct { atomic_bool quit, stalled; atomic_int stage; bool stress, fail; } Loader;
typedef struct { stbtt_fontinfo font; } Font;
enum { STATUS_FONT_PX=25 };

#if !defined(ME2_STARTUP) && !defined(ME2_LOADING_VIEW_ONLY)
static int simulate(void *p) {
    Loader *s=p;
    if (s->stress) {
        atomic_store(&s->stalled,true);
        Uint64 end=SDL_GetTicks64()+2000;
        while (!atomic_load(&s->quit) && SDL_GetTicks64()<end) SDL_Delay(5);
        atomic_store(&s->stalled,false);
    }
    for (int stage=1;stage<=4 && !atomic_load(&s->quit);stage++) {
        Uint64 end=SDL_GetTicks64()+900;
        while (!atomic_load(&s->quit) && SDL_GetTicks64()<end) SDL_Delay(5);
        if (!atomic_load(&s->quit)) atomic_store(&s->stage,s->fail && stage==2 ? -1 : stage);
        if (s->fail && stage==2) break;
    }
    return 0;
}

static int cpu_load(void *p) {
    Loader *s=p;
    volatile uint32_t work=1;
    while (!atomic_load(&s->quit)) {
        for (int i=0;i<32000;i++) work=work*1664525u+1013904223u;
    }
    return 0;
}
#endif

static bool font_open(Font *f, const char *path) {
    FILE *input=fopen(path,"rb");
    if (!input) return false;
    unsigned char chunk[4096];
    bool matches=true;
    for (size_t pos=0;pos<sizeof(korataki);) {
        size_t n=sizeof(korataki)-pos;
        if (n>sizeof(chunk)) n=sizeof(chunk);
        if (fread(chunk,1,n,input)!=n || memcmp(chunk,korataki+pos,n)) { matches=false; break; }
        pos+=n;
    }
    matches=matches && fgetc(input)==EOF && !ferror(input);
    fclose(input);
    return matches && stbtt_InitFont(&f->font,korataki,0);
}

/* The status strings are generated locally and use UTF-8. */
static int codepoint(const char **cursor) {
    const unsigned char *s=(const unsigned char *)*cursor;
    int value=*s++;
    if (value>=0xc0) {
        int extra=value<0xe0 ? 1 : value<0xf0 ? 2 : 3;
        value&=0x7f>>(extra+1);
        while (extra-- && (*s&0xc0)==0x80) value=(value<<6)|(*s++&0x3f);
    }
    *cursor=(const char *)s;
    return value;
}

static SDL_Texture *text_texture(SDL_Renderer *r, Font *font, const char *text, int px, int *tw, int *th) {
    int widths[16]={0}, lines=1;
    float scale=stbtt_ScaleForPixelHeight(&font->font,px);
    float x=0;
    for (const char *p=text;*p;) {
        int cp=codepoint(&p), adv;
        if (cp=='\n') { if (lines==16) break; x=0; lines++; continue; }
        stbtt_GetCodepointHMetrics(&font->font,cp,&adv,NULL);
        x+=adv*scale; widths[lines-1]=(int)(x+0.99f);
    }
    *tw=1;
    for (int i=0;i<lines;i++) if (widths[i]+4>*tw) *tw=widths[i]+4;
    int stride=px*13/10;
    *th=stride*lines+2;
    SDL_Surface *surface=SDL_CreateRGBSurfaceWithFormat(0,*tw,*th,32,SDL_PIXELFORMAT_RGBA32);
    if (!surface) return NULL;
    SDL_FillRect(surface,NULL,0);
    int ascent;
    stbtt_GetFontVMetrics(&font->font,&ascent,NULL,NULL);
    int line=0;
    x=*tw-widths[0]-2;
    for (const char *p=text;*p;) {
        int cp=codepoint(&p), adv, w,h,xoff,yoff;
        if (cp=='\n') { if (++line>=lines) break; x=*tw-widths[line]-2; continue; }
        unsigned char *bitmap=stbtt_GetCodepointBitmap(&font->font,scale,scale,cp,&w,&h,&xoff,&yoff);
        int dx=(int)x+xoff, dy=line*stride+(int)(ascent*scale)+yoff;
        if (bitmap) for (int j=0;j<h;j++) for (int i=0;i<w;i++) {
            if (dx+i<0 || dx+i>=*tw || dy+j<0 || dy+j>=*th) continue;
            Uint8 a=bitmap[j*w+i];
            Uint8 *pix=(Uint8 *)surface->pixels+(dy+j)*surface->pitch+(dx+i)*4;
            if (a>pix[3]) { pix[0]=pix[1]=pix[2]=255; pix[3]=a; }
        }
        stbtt_FreeBitmap(bitmap,NULL);
        stbtt_GetCodepointHMetrics(&font->font,cp,&adv,NULL);
        x+=adv*scale;
    }
    SDL_Texture *texture=SDL_CreateTextureFromSurface(r,surface);
    SDL_FreeSurface(surface);
    if (texture) SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_BLEND);
    return texture;
}

static void paint(SDL_Renderer *r, SDL_Texture *video, int vw, int vh, SDL_Texture *text, int tw, int th) {
    int w,h;
    SDL_GetRendererOutputSize(r,&w,&h);
    SDL_SetRenderDrawColor(r,0,0,0,255);
    SDL_RenderClear(r);
    if (video) {
        double sc=(double)w/vw>(double)h/vh ? (double)w/vw : (double)h/vh;
        int dw=(int)(vw*sc+0.5), dh=(int)(vh*sc+0.5);
        SDL_Rect dst={(w-dw)/2,(h-dh)/2,dw,dh};
        SDL_RenderCopy(r,video,NULL,&dst);
    }
    if (text) {
        SDL_Rect dst={w-w/40-tw,h*3/100,tw,th};
        SDL_RenderCopy(r,text,NULL,&dst);
    }
    SDL_RenderPresent(r);
}

#ifdef ME2_LOADING_VIEW_ONLY
#include "wayland_view.h"
struct LoadingView {
    SDL_Window *window;
    SDL_Renderer *renderer;
    WaylandView *wayland;
    SDL_Surface *canvas;
    SDL_Texture *video, *text;
    Media *media;
    Font font;
    char status[512];
    int vw, vh, tw, th, width;
    bool started, stopped;
};

LoadingView *loading_view_open(SDL_Window *window, const char *wpk, const char *wav, const char *font) {
    LoadingView *v=calloc(1,sizeof(*v));
    if (!v) return NULL;
    v->window=window;
    bool wayland=!strcmp(SDL_GetCurrentVideoDriver(),"wayland");
    if (!wayland) SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION,"0");
    if (!font_open(&v->font,font)) {
        SDL_SetError("could not read the expected Korataki font");
        free(v);
        return NULL;
    }
    if (wayland) {
        v->wayland=wayland_view_open(window);
        if (v->wayland) v->canvas=SDL_CreateRGBSurfaceWithFormat(0,1280,720,32,SDL_PIXELFORMAT_XRGB8888);
        if (v->canvas) v->renderer=SDL_CreateSoftwareRenderer(v->canvas);
    } else v->renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);
    if (!v->renderer) {
        loading_view_close(v);
        return NULL;
    }
    v->media=media_create(wpk,wav);
    return v;
}

void loading_view_tick(LoadingView *v, const LoadingStatus *status) {
    if (!v->stopped && v->media && (status->failure || media_state(v->media)==MEDIA_ERROR)) {
        if (!status->failure) fprintf(stderr,"status-only fallback: loading media unavailable or invalid\n");
        media_cancel(v->media);
        SDL_DestroyTexture(v->video); v->video=NULL;
        v->stopped=true;
    }
    if (!v->stopped && v->media && !v->started && media_state(v->media)==MEDIA_READY) {
        media_start(v->media,true);
        v->started=true;
    }
    MediaFrame frame;
    if (!v->stopped && v->started && media_next_frame(v->media,media_now_ns(),&frame)) {
        if (!v->video || v->vw!=frame.width || v->vh!=frame.height) {
            SDL_DestroyTexture(v->video);
            v->vw=frame.width; v->vh=frame.height;
            v->video=SDL_CreateTexture(v->renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STREAMING,v->vw,v->vh);
        }
        if (v->video) SDL_UpdateTexture(v->video,NULL,frame.rgba,v->vw*4);
        media_release_frame(v->media,&frame);
    }
    int width=1280;
    SDL_GetRendererOutputSize(v->renderer,&width,NULL);
    char formatted[sizeof(v->status)];
    loading_status_format(formatted,sizeof(formatted),status);
    if (width!=v->width || strcmp(v->status,formatted)) {
        snprintf(v->status,sizeof(v->status),"%s",formatted);
        SDL_DestroyTexture(v->text);
        int px=(int)((double)STATUS_FONT_PX*width/1280+0.5);
        v->text=text_texture(v->renderer,&v->font,v->status,px<12 ? 12 : px>90 ? 90 : px,&v->tw,&v->th);
        v->width=width;
    }
    paint(v->renderer,v->video,v->vw,v->vh,v->text,v->tw,v->th);
    if (v->wayland) {
        int w,h;
#if SDL_VERSION_ATLEAST(2, 26, 0)
        SDL_GetWindowSizeInPixels(v->window,&w,&h);
#else
        SDL_GetWindowSize(v->window,&w,&h);
#endif
        wayland_view_show(v->wayland,v->canvas,w,h);
    }
}

void loading_view_close(LoadingView *v) {
    if (!v) return;
    if (v->media) { media_cancel(v->media); media_destroy(v->media); }
    SDL_DestroyTexture(v->text); SDL_DestroyTexture(v->video);
    SDL_DestroyRenderer(v->renderer);
    SDL_FreeSurface(v->canvas);
    wayland_view_close(v->wayland);
#if SDL_VERSION_ATLEAST(2, 28, 0)
    if (!v->wayland && SDL_HasWindowSurface(v->window)) SDL_DestroyWindowSurface(v->window);
#endif
    free(v);
}
#else
static void ms_or_null(char out[32], Sint64 value) {
    if (value<0) strcpy(out,"null");
    else snprintf(out,32,"%lld",(long long)value);
}

int main(int argc, char **argv) {
    bool request_audio=true;
    unsigned quit_ms=0;
    Loader loader={0};
#ifdef ME2_STARTUP
    const char *runner=NULL,*game=NULL,*images=NULL,*docs=NULL;
#endif
    if (argc<4) goto usage;
    for (int i=4;i<argc;i++) {
#ifdef ME2_STARTUP
        if (!strcmp(argv[i],"--runner") && i+1<argc) runner=argv[++i];
        else if (!strcmp(argv[i],"--game") && i+1<argc) game=argv[++i];
        else if (!strcmp(argv[i],"--images") && i+1<argc) images=argv[++i];
        else if (!strcmp(argv[i],"--docs") && i+1<argc) docs=argv[++i];
#else
        if (!strcmp(argv[i],"--stress")) loader.stress=true;
        else if (!strcmp(argv[i],"--no-audio")) request_audio=false;
        else if (!strcmp(argv[i],"--demo-error")) loader.fail=true;
#endif
        else if (!strcmp(argv[i],"--demo-exit-ms") && i+1<argc) {
            char *end; errno=0;
            unsigned long value=strtoul(argv[++i],&end,10);
            if (errno || end==argv[i] || *end || !value || value>UINT_MAX) goto usage;
            quit_ms=(unsigned)value;
        } else goto usage;
    }
#ifdef ME2_STARTUP
    if (!runner || !game || !images || !docs) goto usage;
#endif
    atomic_init(&loader.stage,0); atomic_init(&loader.quit,false); atomic_init(&loader.stalled,false);
    Uint64 t0=SDL_GetTicks64();
    if (SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr,"SDL: %s\n",SDL_GetError()); return 1; }
    SDL_Window *window=SDL_CreateWindow(
#ifdef ME2_STARTUP
                                       "Mass Effect 2",
#else
                                       "Mass Effect 2 — демонстрация загрузки",
#endif
                                       SDL_WINDOWPOS_CENTERED,
                                       SDL_WINDOWPOS_CENTERED,1280,720,SDL_WINDOW_RESIZABLE);
    SDL_Renderer *r=window ? SDL_CreateRenderer(window,-1,SDL_RENDERER_ACCELERATED) : NULL;
    if (!r && window) r=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);
    if (!r) { fprintf(stderr,"window: %s\n",SDL_GetError()); SDL_Quit(); return 1; }
    Font font={0};
    if (!font_open(&font,argv[3])) {
        fprintf(stderr,"Ожидается штатный шрифт Korataki: %s\n",argv[3]);
        SDL_DestroyRenderer(r); SDL_DestroyWindow(window); SDL_Quit(); return 1;
    }
#ifdef ME2_STARTUP
    LoadingStatus snapshot={.phase="проверка файлов",.shaders_unknown=true};
#else
    LoadingStatus snapshot={.phase="подготовка (демо)"};
#endif
    char status[512];
    loading_status_format(status,sizeof(status),&snapshot);
    fprintf(stderr,"%s\n",status);
    int tw=0,th=0,vw=0,vh=0,last_w=1280,last_h=720,last_stage=0;
    int status_font_px=STATUS_FONT_PX;
    SDL_Texture *text=text_texture(r,&font,status,status_font_px,&tw,&th), *video=NULL;
    paint(r,NULL,0,0,text,tw,th);
    Uint64 first_window=SDL_GetTicks64()-t0, prev=SDL_GetTicks64(), max_gap=0, iterations=0;
    Media *media=media_create(argv[1],argv[2]);
#ifdef ME2_STARTUP
    StartupChild child;
    startup_child_open(&child,runner,game,images,docs);
    MediaStats at_d3d9={0};
    bool d3d9_observed=false,handed_off=false,closed_by_window=false;
#else
    SDL_Thread *job=SDL_CreateThread(simulate,"loading-sim",&loader);
    SDL_Thread *load=loader.stress ? SDL_CreateThread(cpu_load,"loading-stress",&loader) : NULL;
#endif
    bool started=false,audio=false,media_stopped=false,exit_stall=false,auto_exit_sent=false;
    MediaStats statistics={0};
    Sint64 first_video=-1;
    for (;;) {
        Uint64 now=SDL_GetTicks64(), gap=now-prev;
        if (gap>max_gap) max_gap=gap;
        prev=now;
        bool stalled=atomic_load(&loader.stalled);
        if (stalled) iterations++;
        if (quit_ms && now-t0>=quit_ms && !auto_exit_sent) {
            SDL_Event e={.type=SDL_QUIT};
            if (SDL_PushEvent(&e)==1) auto_exit_sent=true;
        }
        SDL_Event e; bool quit=false;
        while (SDL_PollEvent(&e)) if (e.type==SDL_QUIT) quit=true;
        if (quit) {
#ifdef ME2_STARTUP
            closed_by_window=true;
#endif
            exit_stall=stalled; break;
        }
#ifdef ME2_STARTUP
        startup_child_poll(&child);
        if (child.d3d9 && !d3d9_observed) { at_d3d9=media_stats(media); d3d9_observed=true; }
        if (!handed_off && child.first_present && !child.input_pending && !child.error[0]) {
            handed_off=true;
            if (!media_stopped) {
                statistics=media_stats(media);
                media_cancel(media);
                media_stopped=true;
            }
            SDL_HideWindow(window);
        }
        if (handed_off) {
            if (child.reaped && !child.input_pending) break;
            SDL_Delay(10);
            continue;
        }
        int stage=(int)child.revision;
        bool terminal=child.error[0];
#else
        int stage=job ? atomic_load(&loader.stage) : -1;
        bool terminal=stage==4 || stage<0;
#endif
        bool fallback=!terminal && media_state(media)==MEDIA_ERROR;
        if (!media_stopped && (terminal || fallback)) {
            if (fallback) fprintf(stderr,"status-only fallback: loading media unavailable or invalid\n");
            statistics=media_stats(media);
            media_cancel(media);
            media_stopped=true;
            SDL_DestroyTexture(video); video=NULL;
        }
        if (!media_stopped && !started && media_state(media)==MEDIA_READY) {
            audio=media_start(media,request_audio); started=true;
            if (!audio) fprintf(stderr,"loading audio disabled or unavailable; using monotonic clock\n");
        }
        MediaFrame frame;
        bool new_video=false;
        if (!media_stopped && started && media_next_frame(media,media_now_ns(),&frame)) {
            if (!video || vw!=frame.width || vh!=frame.height) {
                SDL_DestroyTexture(video);
                vw=frame.width; vh=frame.height;
                video=SDL_CreateTexture(r,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STREAMING,vw,vh);
            }
            new_video=video && SDL_UpdateTexture(video,NULL,frame.rgba,vw*4)==0;
            media_release_frame(media,&frame);
        }
        int w,h;
        SDL_GetRendererOutputSize(r,&w,&h);
        if (stage!=last_stage || w!=last_w || h!=last_h) {
#ifdef ME2_STARTUP
            snapshot=child.status;
            snapshot.shaders_unknown=true;
#else
            snapshot.phase=stage<0 ? "ошибка (демо)" : stage==4 ? "первый кадр (демо)" : "загрузка (демо)";
            snapshot.files=stage>=1 ? 8 : 0; snapshot.file_total=stage>=1 ? 8 : 0;
            snapshot.libraries=stage>=2 ? 4 : 0; snapshot.library_total=stage>=1 ? 4 : 0;
            snapshot.shaders=stage>=3 ? 12 : 0; snapshot.compiled=stage>=3 ? 8 : 0; snapshot.cached=stage>=3 ? 4 : 0;
            snapshot.failure=stage<0 ? "Имитация ошибки загрузки" : NULL;
#endif
            loading_status_format(status,sizeof(status),&snapshot);
            SDL_DestroyTexture(text);
            int px=(int)((double)STATUS_FONT_PX*w/1280+0.5);
            status_font_px=px<12 ? 12 : px>90 ? 90 : px;
            text=text_texture(r,&font,status,status_font_px,&tw,&th);
            last_stage=stage; last_w=w; last_h=h;
        }
        paint(r,video,vw,vh,text,tw,th);
        if (first_video<0 && new_video) first_video=(Sint64)(SDL_GetTicks64()-t0);
        SDL_Delay(4);
    }
    atomic_store(&loader.quit,true);
    media_cancel(media);
    if (!media_stopped) statistics=media_stats(media);
    SDL_DestroyTexture(text); SDL_DestroyTexture(video);
    SDL_DestroyRenderer(r); SDL_DestroyWindow(window);
#ifdef ME2_STARTUP
    startup_child_close(&child);
#else
    if (job) SDL_WaitThread(job,NULL);
    if (load) SDL_WaitThread(load,NULL);
#endif
    media_destroy(media);
    SDL_Quit();
    char video_ms[32]; ms_or_null(video_ms,first_video);
    printf("{\"first_window_ms\":%llu,\"first_video_ms\":%s,\"max_event_gap_ms\":%llu,"
           "\"frames_dropped\":%llu,\"audio_underruns\":%llu,\"audio_frames_consumed\":%llu,"
           "\"iterations_during_stall\":%llu,\"exit_while_stalled\":%d,\"audio_active\":%d,\"status_font_px\":%d",
           (unsigned long long)first_window,video_ms,(unsigned long long)max_gap,
           (unsigned long long)statistics.frames_dropped,(unsigned long long)statistics.audio_underruns,
           (unsigned long long)statistics.audio_frames_consumed,(unsigned long long)iterations,exit_stall,audio,status_font_px);
#ifdef ME2_STARTUP
    printf(",\"entry_reached\":%d,\"d3d9_reached\":%d,\"visible_frame\":%d,\"runner_exit_code\":%d,"
           "\"child_reaped\":%d,\"child_signal\":%d,\"closed_by_window\":%d,\"files_done\":%u,\"files_total\":%u,"
           "\"video_frames_after_d3d9\":%llu,\"audio_frames_after_d3d9\":%llu",
           child.entry,child.d3d9,handed_off,child.exit_code,child.reaped,child.signal_number,closed_by_window,child.status.files,child.status.file_total,
           (unsigned long long)(d3d9_observed && statistics.frames_shown>=at_d3d9.frames_shown ? statistics.frames_shown-at_d3d9.frames_shown : 0),
           (unsigned long long)(d3d9_observed && statistics.audio_frames_consumed>=at_d3d9.audio_frames_consumed ? statistics.audio_frames_consumed-at_d3d9.audio_frames_consumed : 0));
#endif
    puts("}");
    return 0;
usage:
#ifdef ME2_STARTUP
    fprintf(stderr,"Usage: %s PACK WAV FONT --runner EXEC --game GAME --images GENERATED --docs STATE [--demo-exit-ms N]\n",argv[0]);
#else
    fprintf(stderr,"Usage: %s PACK WAV FONT [--stress] [--no-audio] [--demo-error] [--demo-exit-ms N]\n",argv[0]);
#endif
    return 2;
}
#endif
