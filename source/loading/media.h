#ifndef ME2_LOADING_MEDIA_H
#define ME2_LOADING_MEDIA_H
#include <SDL.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct Media Media;
typedef enum { MEDIA_BUFFERING, MEDIA_READY, MEDIA_ERROR } MediaState;
typedef struct { const uint8_t *rgba; int width, height; unsigned slot; } MediaFrame;
typedef struct { uint64_t frames_shown, frames_dropped, audio_underruns, audio_frames_consumed; } MediaStats;

Media *media_create(const char *pack, const char *wav);
MediaState media_state(const Media *);
bool media_start(Media *, bool request_audio);
uint64_t media_now_ns(void);
uint32_t media_frame_index(uint64_t audio_samples, uint32_t fps, uint32_t count);
/* Singular render-side consumer: release a published frame after its texture upload. */
bool media_next_frame(Media *, uint64_t now_ns, MediaFrame *out);
void media_release_frame(Media *, const MediaFrame *);
MediaStats media_stats(const Media *);
/* Nonblocking: signal the worker and silence subsequent audio callbacks. */
void media_cancel(Media *);
/* Final teardown only; can wait for the media worker and audio device. */
void media_destroy(Media *);
#ifdef MEDIA_TEST
void media_test_audio(Media *, int16_t *, unsigned frames);
uint64_t media_test_position(uint64_t base, uint64_t frames, uint64_t anchor, uint64_t now);
#endif
#endif
