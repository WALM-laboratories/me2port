/* Desktop audio output for the ME2 runner.
 *
 * The shared OpenAL/DirectSound HLE (hle_al.c) mixes into a front-end device
 * when hle_al_out_open is installed; without it the mixer falls back to its
 * AAudio or null sink. ME1 installs an SDL2 device from its Linux front end.
 * ME2 has no such front end, so Bink video and engine audio were mixed and
 * discarded. This file installs the same SDL2 device for both runners.
 *
 * The device is opened lazily on the guest's first alcOpenDevice or
 * DirectSoundCreate, then the SDL audio thread pulls hle_al_render.
 * ME2_AUDIO=0 leaves the hooks unset (null/AAudio fallback stays available). */
#define _GNU_SOURCE
#include "hle.h"
#include "audio.h"
#include <SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SDL_AudioDeviceID device;
static pthread_mutex_t audio_lock = PTHREAD_MUTEX_INITIALIZER;
static int opened_rate;
static char label[96];
static int installed;

static void SDLCALL mix_callback(void *user, Uint8 *stream, int bytes) {
    (void)user;
    if (bytes > 0) hle_al_render((int16_t *)stream, bytes / 4);
}

/* Returns the device rate, or 0 when no device is available. */
static int open_device(int rate, const char **name) {
    pthread_mutex_lock(&audio_lock);
    if (opened_rate) {
        *name = label;
        int current = opened_rate;
        pthread_mutex_unlock(&audio_lock);
        return current;
    }
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "[me2] audio: SDL_InitSubSystem: %s\n", SDL_GetError());
        pthread_mutex_unlock(&audio_lock);
        return 0;
    }
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = rate;
    want.format = AUDIO_S16SYS;   /* the mixer produces interleaved stereo s16 */
    want.channels = 2;
    want.samples = rate > 32000 ? 1024 : 512;
    want.callback = mix_callback;
    device = SDL_OpenAudioDevice(NULL, 0, &want, &have,
                                 SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | SDL_AUDIO_ALLOW_SAMPLES_CHANGE);
    if (!device) {
        fprintf(stderr, "[me2] audio: SDL_OpenAudioDevice: %s\n", SDL_GetError());
        pthread_mutex_unlock(&audio_lock);
        return 0;
    }
    snprintf(label, sizeof label, "SDL2 %s",
             SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "audio");
    opened_rate = have.freq;
    *name = label;
    fprintf(stderr, "[me2] audio: %s, %d Hz, %d frames per callback\n", label, have.freq, have.samples);
    pthread_mutex_unlock(&audio_lock);
    return opened_rate;
}

static void start_device(void) {
    if (device) SDL_PauseAudioDevice(device, 0);
}

void me2_audio_install(void) {
    const char *off = getenv("ME2_AUDIO");
    if (off && !strcmp(off, "0")) {
        fprintf(stderr, "[me2] audio: disabled by ME2_AUDIO=0\n");
        return;
    }
    if (installed) return;
    installed = 1;
    hle_al_out_open = open_device;
    hle_al_out_start = start_device;
}

void me2_audio_shutdown(void) {
    pthread_mutex_lock(&audio_lock);
    if (device) {
        SDL_PauseAudioDevice(device, 1);
        SDL_CloseAudioDevice(device);
        device = 0;
        opened_rate = 0;
    }
    pthread_mutex_unlock(&audio_lock);
}
