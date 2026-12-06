#include "media.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>

static void wait_ready(Media *m, MediaState state) {
    uint64_t end = SDL_GetTicks64() + 2000;
    while (media_state(m) == MEDIA_BUFFERING && SDL_GetTicks64() < end) SDL_Delay(1);
    assert(media_state(m) == state);
}

int main(int argc, char **argv) {
    assert(argc == 4);
    assert(media_frame_index(0,24,2) == 0 && media_frame_index(1999,24,2) == 0);
    assert(media_frame_index(2000,24,2) == 1 && media_frame_index(4000,24,2) == 0);
    assert(media_test_position(3900,512,1000,1000)==3900);
    assert(media_frame_index(media_test_position(3900,512,1000,1000+2500000),24,2)==0);
    assert(media_test_position(3900,100,1000,1000+10000000)==4000);
    Media *m = media_create(argv[3], argv[2]);
    assert(m);
    wait_ready(m, MEDIA_ERROR);
    media_destroy(m);

    m = media_create(argv[1], argv[2]);
    assert(m);
    wait_ready(m, MEDIA_READY);
    assert(!media_start(m, false));
    MediaFrame frame;
    assert(media_next_frame(m, media_now_ns(), &frame));
    assert(frame.width == 1 && frame.height == 1 && frame.rgba);
    media_release_frame(m, &frame);
    int16_t buffer[1024];
    for (int k = 0; k < 4; ++k) {
        media_test_audio(m, buffer, 512);
        for (int i = 0; i < 512; ++i) {
            int expected = (k*512+i) % 2000;
            assert(buffer[2*i] == expected && buffer[2*i+1] == -expected);
        }
    }
    assert(media_stats(m).audio_frames_consumed == 2048);
    media_cancel(m);
    memset(buffer, 1, sizeof(buffer));
    media_test_audio(m, buffer, 512);
    for (int i = 0; i < 1024; ++i) assert(buffer[i] == 0);
    assert(media_stats(m).audio_frames_consumed == 2048);
    media_destroy(m);
    puts("media tests passed");
}
