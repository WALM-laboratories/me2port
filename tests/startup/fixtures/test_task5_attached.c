/* Run behavior fixtures on modules already loaded/attached by the real runner. */
#define main task5_unused_runner_main
#include "../../../source/startup/runner.c"
#undef main
#define TASK5_ATTACHED_RUNNER
#include "test_bink_pan.c"
#include "test_nvtt_compat.c"

int main(int argc, char **argv) {
    if (argc != 6) return 2;
    bool bink = !strcmp(argv[4], "bink"), nvtt = !strcmp(argv[4], "nvtt");
    if (!bink && !nvtt) return 2;
    if (bink) CHECK(setenv("ME1_AL_SINK", "null", 1) == 0);
    startup_events_fd(fileno(stdout));
    Launch launch = {.game=argv[1], .images=argv[2], .docs=argv[3]};
    if (prepare_guest(&launch)) return 3;
    if (bink) {
        char movie_dir[PATH_MAX];
        int n = snprintf(movie_dir, sizeof movie_dir, "%s/BioGame/Movies", argv[1]);
        CHECK(n > 0 && (size_t)n < sizeof movie_dir);
        return bink_after_attach(&modules[STARTUP_BINK].module, "observer.bin", movie_dir, argv[5]);
    }
    return nvtt_after_attach(&modules[STARTUP_NVTT].module, "observer.bin");
}
