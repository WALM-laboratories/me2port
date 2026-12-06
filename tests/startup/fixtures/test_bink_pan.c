/* Headless: test_bink_pan <images> <observer.bin> <movie-dir> <movie-basename>. */
#include "nvtt_bink_guest.h"

DECLARE_GUEST(binkw32);
static uint32_t original_create, buffers[2];
static unsigned captured;

static void observe_create(CPU *c) {
    uint32_t desc = fixture_arg(c, 1), result_slot = fixture_arg(c, 2);
    dispatch_call(c, original_create);
    if (!c->eax && result_slot && desc && !(rd32(desc + 4) & 1)) {
        CHECK(captured < 2);
        buffers[captured++] = rd32(result_slot);
    }
}

static int32_t pan_state(uint32_t buffer) {
    uint32_t args[] = {buffer, fixture_alloc(4)};
    CHECK(rt_call(&g_cpu, rd32(rd32(buffer) + 7 * 4), 2, args) == 0);
    return (int32_t)rd32(args[1]);
}

static void expect(int32_t first, int32_t second) {
    int32_t a = pan_state(buffers[0]), b = pan_state(buffers[1]);
    printf("DirectSound pan: %d / %d (expected %d / %d)\n", a, b, first, second);
    CHECK(a == first && b == second);
}

static uint32_t load_movie_bytes(const char *dir, const char *basename) {
    char path[PATH_MAX];
    int n = snprintf(path, sizeof path, "%s/%s", dir, basename);
    CHECK(n > 0 && (size_t)n < sizeof path);
    FILE *f = fopen(path, "rb");
    CHECK(f && fseek(f, 0, SEEK_END) == 0);
    long size = ftell(f);
    CHECK(size >= 4 && size <= 32 * 1024 * 1024 && fseek(f, 0, SEEK_SET) == 0);
    uint32_t bytes = fixture_alloc((unsigned)size);
    CHECK(fread(M + bytes, 1, (size_t)size, f) == (size_t)size && fclose(f) == 0);
    CHECK(!memcmp(M + bytes, "BIK", 3));
    return bytes;
}

#ifndef TASK5_ATTACHED_RUNNER
int main(int argc, char **argv) {
    if (argc != 5) {
        fprintf(stderr, "usage: %s <images> <observer.bin> <movie-dir> <movie-basename>\n", argv[0]);
        return 2;
    }
    CHECK(setenv("ME1_AL_SINK", "null", 1) == 0);
    rt_init();
    /* Run with a scratch cwd; only the movie directory is a game mount. */
    hle_fs_init(argv[3], ".", ".");
    Module local_bk = GUEST_MODULE(binkw32, "binkw32.dll");
    Module *bk = &local_bk;
    fixture_load(bk, argv[1], "binkw32", binkw32_image_crc);
    const char *observer_image = argv[2], *movie_basename = argv[4];
    const char *movie_dir = argv[3];
    const char prefix[] = "C:\\MassEffect2\\";
#else
static int bink_after_attach(Module *bk, const char *observer_image, const char *movie_dir,
                             const char *movie_basename) {
    const char prefix[] = "C:\\MassEffect2\\BioGame\\Movies\\";
#endif
    static const FuncEntry funcs[] = {{0x13300000, observe_create, 0}};
    Module observer = {.name="bink-pan-observer", .base=0x13300000, .size=16, .funcs=funcs, .nfuncs=1};
    CHECK(!rt_module_at(observer.base));
    rt_load_module(&observer, observer_image);

    uint32_t args[] = {0, fixture_alloc(4), 0};
    CHECK(hle_call("dsound.dll", "#11", 3, args) == 0);
    uint32_t ds = rd32(args[1]);
    CHECK(ds);
    uint32_t vtable = rd32(ds), observed = fixture_alloc(48);
    memcpy(M + observed, M + vtable, 48);
    original_create = rd32(vtable + 12);
    wr32(observed + 12, funcs[0].va);
    wr32(ds, observed);
    uint32_t coop[] = {ds, 0x00010012u, 2};
    CHECK(rt_call(&g_cpu, rd32(vtable + 24), 3, coop) == 0);
    uint32_t open_ds = rt_find_export(bk, "_BinkOpenDirectSound@4");
    CHECK(open_ds && GUEST_CALL(bk, "_BinkSetSoundSystem@8", 0, open_ds, ds));
    CHECK(!strpbrk(movie_basename, "\\/:") && strlen(movie_basename) < 256);
    size_t path_len = sizeof prefix + strlen(movie_basename);
    uint32_t movie = fixture_alloc((unsigned)path_len);
    snprintf((char *)M + movie, path_len, "%s%s", prefix, movie_basename);
    uint32_t h1 = GUEST_CALL(bk, "_BinkOpen@8", 0, movie, 0);
    CHECK(h1 && captured == 1 && buffers[0]);
    uint32_t data = load_movie_bytes(movie_dir, movie_basename);
    uint32_t h2 = GUEST_CALL(bk, "_BinkOpen@8", 0, data, 0x04000000u /* BINKFROMMEMORY */);
    CHECK(h2 && h1 != h2 && captured == 2 && buffers[1] && buffers[0] != buffers[1]);
    CHECK(rd32(h1) == 1280 && rd32(h1 + 4) == 720 && rd32(h1 + 8) > 0);
    for (unsigned offset = 0; offset <= 8; offset += 4)
        CHECK(rd32(h1 + offset) == rd32(h2 + offset));
    uint32_t track = GUEST_CALL(bk, "_BinkGetTrackID@8", 0, h1, 0);
    CHECK(track == GUEST_CALL(bk, "_BinkGetTrackID@8", 0, h2, 0));
    expect(0, 0);
    GUEST_CALL(bk, "_BinkSetPan@12", 0, h1, track, 0);
    expect(-10000, 0);
    GUEST_CALL(bk, "_BinkSetPan@12", 0, h2, track, 65536);
    expect(-10000, 10000);
    GUEST_CALL(bk, "_BinkSetPan@12", 0, 0, track, 32768);
    GUEST_CALL(bk, "_BinkSetPan@12", 0, h1, track ^ 0x80000000u, 32768);
    expect(-10000, 10000);
    GUEST_CALL(bk, "_BinkSetPan@12", 0, h1, track, 32768);
    expect(0, 10000);
    GUEST_CALL(bk, "_BinkDoFrame@4", 0, h1);
    GUEST_CALL(bk, "_BinkDoFrame@4", 0, h2);
    GUEST_CALL(bk, "_BinkClose@4", 0, h1);
    CHECK(pan_state(buffers[1]) == 10000);
    GUEST_CALL(bk, "_BinkClose@4", 0, h2);
    wr32(ds, vtable);
    rt_call(&g_cpu, rd32(vtable + 8), 1, &ds);
    puts("PASS Bink DirectSound pan state (file and memory input)");
    return 0;
}
