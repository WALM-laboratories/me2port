#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include "media.h"
#include <stdatomic.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <webp/decode.h>

enum { RATE=48000, AUDIO=8192, SLOTS=3, MAX_W=1920, MAX_H=1080, MAX_FILE_FRAME=8*1024*1024 };
enum { FREE, READY, HELD };
typedef struct { uint64_t offset; uint32_t bytes; } Entry;
typedef struct { atomic_int state; uint64_t seq; int w,h; uint8_t *pixels; } Slot;
struct Media {
    char *pack, *wav;
    SDL_Thread *worker;
    SDL_AudioDeviceID device;
    bool owns_audio;
    atomic_bool cancel, started, audio;
    atomic_int state;
    uint64_t start_ns, last_frame;
    uint32_t fps, count;
    Slot slots[SLOTS];
    uint8_t pcm[AUDIO*4];
    atomic_uint_fast64_t write, read, consumed, underrun, shown, dropped;
    atomic_uint_fast64_t clock_version, clock_base, clock_frames, clock_anchor;
};

uint64_t media_now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec*1000000000+(uint64_t)t.tv_nsec;
}

uint32_t media_frame_index(uint64_t samples, uint32_t fps, uint32_t count) {
    return fps && fps <= RATE && count ? (uint32_t)((samples/(RATE/fps))%count) : 0;
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static bool at(FILE *f, uint64_t off) { return off <= INT64_MAX && !fseeko(f,(off_t)off,SEEK_SET); }
static uint64_t file_bytes(FILE *f) {
    if (fseeko(f,0,SEEK_END)) return 0;
    off_t end=ftello(f);
    return end>0 && at(f,0) ? (uint64_t)end : 0;
}
static bool get(FILE *f, void *p, size_t n) { return fread(p,1,n,f)==n; }

static Entry *read_index(FILE *f, Media *m) {
    uint8_t b[16]; uint64_t bytes=file_bytes(f);
    if (!get(f,b,16) || memcmp(b,"M2V1",4) || le32(b+12)) return NULL;
    m->fps=le32(b+4); m->count=le32(b+8);
    if (!m->fps || m->fps>60 || RATE%m->fps || !m->count || m->count>100000) return NULL;
    uint64_t end=16ull+12ull*m->count;
    if (end>bytes) return NULL;
    Entry *idx=calloc(m->count,sizeof(*idx));
    if (!idx) return NULL;
    for (uint32_t i=0;i<m->count;i++) {
        if (atomic_load(&m->cancel) || !get(f,b,12)) goto bad;
        uint64_t offset=le32(b)|((uint64_t)le32(b+4)<<32);
        uint32_t n=le32(b+8);
        if (offset!=end || n<12 || n>MAX_FILE_FRAME || n>bytes-end) goto bad;
        idx[i]=(Entry){offset,n}; end+=n;
    }
    if (end==bytes) return idx;
bad:
    free(idx); return NULL;
}

static bool wav_data(FILE *f, Media *m, uint64_t samples, uint64_t *offset) {
    uint8_t b[16]; uint64_t bytes=file_bytes(f);
    if (!get(f,b,12) || memcmp(b,"RIFF",4) || memcmp(b+8,"WAVE",4)) return false;
    uint64_t end=8ull+le32(b+4), pos=12;
    bool fmt=false;
    if (end>bytes) return false;
    while (!atomic_load(&m->cancel) && pos+8<=end && at(f,pos) && get(f,b,8)) {
        uint32_t n=le32(b+4); pos+=8;
        if ((uint64_t)n+(n&1u)>end-pos) return false;
        if (!memcmp(b,"fmt ",4)) {
            if (n<16 || !get(f,b,16) || le32(b)!=0x00020001 || le32(b+4)!=RATE ||
                le32(b+8)!=RATE*4 || le32(b+12)!=0x00100004) return false;
            fmt=true;
        } else if (!memcmp(b,"data",4)) {
            *offset=pos; return fmt && n==samples*4;
        }
        pos+=(uint64_t)n+(n&1u);
    }
    return false;
}

static uint64_t estimate_position(uint64_t base, uint64_t frames, uint64_t anchor, uint64_t now) {
    uint64_t elapsed=now>anchor ? now-anchor : 0;
    uint64_t played=elapsed/(1000000000/RATE);
    return base+(played<frames ? played : frames);
}

static uint64_t timeline(Media *m, uint64_t now) {
    if (atomic_load(&m->audio)) {
        for (unsigned attempt=0;attempt<4;attempt++) {
            uint64_t version=atomic_load(&m->clock_version);
            if (version&1) continue;
            uint64_t base=atomic_load(&m->clock_base), frames=atomic_load(&m->clock_frames);
            uint64_t anchor=atomic_load(&m->clock_anchor);
            if (atomic_load(&m->clock_version)==version) return estimate_position(base,frames,anchor,now);
        }
        /* A callback is publishing a quantum; the already-submitted PCM minus
           one quantum is conservative until the next render iteration. */
        uint64_t submitted=atomic_load(&m->consumed);
        return submitted>512 ? submitted-512 : 0;
    }
    uint64_t ns=now>=m->start_ns ? now-m->start_ns : 0;
    return (ns/1000000)*48;
}

static bool refill(Media *m, FILE *wav, uint64_t start, uint64_t period) {
    uint64_t wr=atomic_load(&m->write), rd=atomic_load(&m->read);
    while (wr-rd < AUDIO && !atomic_load(&m->cancel)) {
        unsigned dst=wr%AUDIO;
        uint64_t src=wr%period, n=AUDIO-(wr-rd);
        if (n>AUDIO-dst) n=AUDIO-dst;
        if (n>period-src) n=period-src;
        if (!at(wav,start+src*4) || !get(wav,m->pcm+dst*4,n*4)) return false;
        wr+=n;
        atomic_store(&m->write,wr);
    }
    return true;
}

static FILE *open_media_file(const char *path) {
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NONBLOCK);
    if (fd<0) return NULL;
    struct stat s;
    FILE *f=fstat(fd,&s)==0 && S_ISREG(s.st_mode) ? fdopen(fd,"rb") : NULL;
    if (!f) close(fd);
    return f;
}

static int worker(void *arg) {
    Media *m=arg;
    FILE *pack=open_media_file(m->pack), *wav=open_media_file(m->wav);
    Entry *index=pack ? read_index(pack,m) : NULL;
    uint8_t *encoded=NULL;
    uint64_t offset=0, seq=0;
    if (!index || !wav) goto error;
    uint64_t period=(uint64_t)m->count*(RATE/m->fps);
    if (!wav_data(wav,m,period,&offset)) goto error;
    encoded=malloc(MAX_FILE_FRAME);
    if (!encoded) goto error;
    while (!atomic_load(&m->cancel)) {
        if (!refill(m,wav,offset,period)) goto error;
        uint64_t due=atomic_load(&m->started) ? timeline(m,media_now_ns())/(RATE/m->fps) : 0;
        if (seq<due) seq=due;
        Slot *slot=NULL;
        if (seq-due<SLOTS) for (unsigned i=0;i<SLOTS;i++) {
            if (atomic_load(&m->slots[i].state)==FREE) { slot=&m->slots[i]; break; }
        }
        if (!slot) { SDL_Delay(1); continue; }
        Entry e=index[seq%m->count];
        WebPBitstreamFeatures features;
        if (!at(pack,e.offset) || !get(pack,encoded,e.bytes) ||
            WebPGetFeatures(encoded,e.bytes,&features)!=VP8_STATUS_OK || features.has_animation ||
            features.width<=0 || features.width>MAX_W || features.height<=0 || features.height>MAX_H)
            goto error;
        int w=features.width,h=features.height;
        if (!WebPDecodeRGBAInto(encoded,e.bytes,slot->pixels,(size_t)w*h*4,w*4)) goto error;
        slot->w=w; slot->h=h; slot->seq=seq++;
        atomic_store(&slot->state,READY);
        if (atomic_load(&m->state)==MEDIA_BUFFERING && atomic_load(&m->write)>=2048)
            atomic_store(&m->state,MEDIA_READY);
    }
    goto done;
error:
    atomic_store(&m->state,MEDIA_ERROR);
done:
    if (pack) fclose(pack);
    if (wav) fclose(wav);
    free(index); free(encoded);
    return 0;
}

static void audio_cb(void *arg, Uint8 *dst, int bytes) {
    Media *m=arg;
    memset(dst,0,(size_t)bytes);
    if (atomic_load(&m->cancel)) return;
    uint64_t anchor=media_now_ns();
    uint64_t rd=atomic_load(&m->read), available=atomic_load(&m->write)-rd;
    unsigned wanted=(unsigned)bytes/4, n=available<wanted ? (unsigned)available : wanted;
    unsigned head=AUDIO-(rd%AUDIO);
    if (head>n) head=n;
    memcpy(dst,m->pcm+(rd%AUDIO)*4,head*4);
    memcpy(dst+head*4,m->pcm,(n-head)*4);
    atomic_store(&m->read,rd+n);
    atomic_fetch_add(&m->clock_version,1);
    atomic_store(&m->clock_base,rd);
    atomic_store(&m->clock_frames,n);
    atomic_store(&m->clock_anchor,anchor);
    atomic_store(&m->consumed,rd+n);
    atomic_fetch_add(&m->clock_version,1);
    if (n<wanted) atomic_fetch_add(&m->underrun,1);
}

#ifdef MEDIA_TEST
void media_test_audio(Media *m, int16_t *dst, unsigned frames) { audio_cb(m,(Uint8 *)dst,(int)frames*4); }
uint64_t media_test_position(uint64_t base, uint64_t frames, uint64_t anchor, uint64_t now) {
    return estimate_position(base,frames,anchor,now);
}
#endif

Media *media_create(const char *pack, const char *wav) {
    Media *m=calloc(1,sizeof(*m));
    if (!m) return NULL;
    m->last_frame=UINT64_MAX;
    atomic_init(&m->state,MEDIA_BUFFERING);
    atomic_init(&m->cancel,false); atomic_init(&m->started,false); atomic_init(&m->audio,false);
    atomic_init(&m->read,0); atomic_init(&m->write,0); atomic_init(&m->consumed,0);
    atomic_init(&m->underrun,0); atomic_init(&m->shown,0); atomic_init(&m->dropped,0);
    atomic_init(&m->clock_version,0); atomic_init(&m->clock_base,0);
    atomic_init(&m->clock_frames,0); atomic_init(&m->clock_anchor,0);
    m->pack=strdup(pack); m->wav=strdup(wav);
    for (unsigned i=0;i<SLOTS;i++) atomic_init(&m->slots[i].state,FREE);
    for (unsigned i=0;i<SLOTS;i++) {
        m->slots[i].pixels=malloc(MAX_W*MAX_H*4u);
        if (!m->slots[i].pixels) { media_destroy(m); return NULL; }
    }
    if (m->pack && m->wav) m->worker=SDL_CreateThread(worker,"loading-media",m);
    if (m->worker) return m;
    media_destroy(m); return NULL;
}

MediaState media_state(const Media *m) { return m ? atomic_load(&m->state) : MEDIA_ERROR; }

bool media_start(Media *m, bool request_audio) {
    if (media_state(m)!=MEDIA_READY || atomic_load(&m->cancel)) return false;
    if (atomic_load(&m->started)) return atomic_load(&m->audio);
    if (request_audio && SDL_InitSubSystem(SDL_INIT_AUDIO)==0) {
        m->owns_audio=true;
        SDL_AudioSpec spec={0};
        spec.freq=RATE; spec.format=AUDIO_S16LSB; spec.channels=2; spec.samples=512;
        spec.callback=audio_cb; spec.userdata=m;
        m->device=SDL_OpenAudioDevice(NULL,0,&spec,NULL,0);
    }
    m->start_ns=media_now_ns();
    atomic_store(&m->audio,m->device!=0);
    atomic_store(&m->started,true);
    if (m->device) SDL_PauseAudioDevice(m->device,0);
    return m->device!=0;
}

bool media_next_frame(Media *m, uint64_t now, MediaFrame *out) {
    if (media_state(m)!=MEDIA_READY || !atomic_load(&m->started) || atomic_load(&m->cancel)) return false;
    uint64_t due=timeline(m,now)/(RATE/m->fps);
    int best=-1;
    for (int i=0;i<SLOTS;i++) {
        Slot *s=&m->slots[i];
        if (atomic_load(&s->state)!=READY || s->seq>due) continue;
        if (best<0 || s->seq>m->slots[best].seq) best=i;
    }
    if (best<0) return false;
    Slot *s=&m->slots[best];
    for (int i=0;i<SLOTS;i++) if (i!=best && atomic_load(&m->slots[i].state)==READY && m->slots[i].seq<s->seq)
        atomic_store(&m->slots[i].state,FREE);
    atomic_store(&s->state,HELD);
    uint64_t prior=m->last_frame==UINT64_MAX ? 0 : m->last_frame+1;
    if (s->seq>prior) atomic_fetch_add(&m->dropped,s->seq-prior);
    m->last_frame=s->seq;
    *out=(MediaFrame){s->pixels,s->w,s->h,(unsigned)best};
    atomic_fetch_add(&m->shown,1);
    return true;
}

void media_release_frame(Media *m, const MediaFrame *f) { atomic_store(&m->slots[f->slot].state,FREE); }
MediaStats media_stats(const Media *m) {
    return m ? (MediaStats){atomic_load(&m->shown),atomic_load(&m->dropped),atomic_load(&m->underrun),atomic_load(&m->consumed)} : (MediaStats){0};
}
void media_cancel(Media *m) { if (m) atomic_store(&m->cancel,true); }
void media_destroy(Media *m) {
    if (!m) return;
    media_cancel(m);
    if (m->device) SDL_CloseAudioDevice(m->device);
    if (m->owns_audio) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    if (m->worker) SDL_WaitThread(m->worker,NULL);
    for (unsigned i=0;i<SLOTS;i++) free(m->slots[i].pixels);
    free(m->pack); free(m->wav); free(m);
}
