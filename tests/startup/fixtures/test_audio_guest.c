/* Audio routing fixture: Bink's dynamic DSOUND.DLL path and the desktop device.
 *
 * Bink loads DSOUND.DLL and resolves DirectSoundCreate at runtime
 * (binkw32 13511c5c / 13511c7c), so the module must be visible through the
 * guest loader, not only to static imports. The created device must be backed
 * by the installed desktop output (SDL2 dummy here), and its software buffer
 * must advance while the device pulls hle_al_render. */
#define main unused_runner_main
#include "runner.c"
#undef main
#include "audio.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "audio fixture:%d: %s\n", __LINE__, #expr); exit(1); \
} } while (0)

static const uint32_t sentinel = 0x5a5a1234;

static uint32_t invoke(uint32_t entry, unsigned argc, const uint32_t *args) {
    CPU *c = rt_cur();
    uint32_t sp = c->esp;
    CHECK(entry);
    push32(c, sentinel);
    for (unsigned i = argc; i; --i) push32(c, args[i-1]);
    push32(c, 0xfffffff0);
    dispatch_call(c, entry);
    CHECK(c->esp == sp-4 && pop32(c) == sentinel);
    return c->eax;
}

static uint32_t kernel(const char *name, unsigned argc, const uint32_t *args) {
    return invoke(hle_resolve_impl("kernel32.dll", name), argc, args);
}

static uint32_t proc(uint32_t module, const char *name, unsigned ordinal) {
    uint32_t args[] = {module, name ? gstrdup(name) : ordinal};
    return kernel("GetProcAddress", 2, args);
}

static void fill_sine(uint32_t data, uint32_t bytes) {
    int16_t *p = (int16_t *)(M + data);
    unsigned frames = bytes / 4;
    for (unsigned i = 0; i < frames; ++i) {
        int16_t v = (int16_t)(12000.0 * sin(2.0 * 3.141592653589793 * 440.0 * i / 48000.0));
        p[2 * i] = v;
        p[2 * i + 1] = v;
    }
}

int main(int argc, char **argv) {
    CHECK(argc == 3);
    CHECK(setenv("SDL_AUDIODRIVER", "dummy", 1) == 0);
    Launch launch = {.game=argv[2], .docs=argv[2], .images=argv[1], .audit=true};
    startup_events_fd(fileno(stdout));
    CHECK(prepare_guest(&launch) == 0);

    /* --- Bink's runtime path: LoadLibraryA + GetProcAddress + DirectSoundCreate --- */
    uint32_t name = gstrdup("DSOUND.DLL");
    uint32_t module = kernel("LoadLibraryA", 1, &name);
    CHECK(module);
    CHECK(kernel("GetModuleHandleA", 1, &name) == module);
    uint32_t create = proc(module, "DirectSoundCreate", 0);
    CHECK(create);
    uint32_t ordinal = proc(module, NULL, 1);   /* the static ordinal import */
    CHECK(ordinal);

    uint32_t out = ghalloc(4, 1);
    uint32_t create_args[] = {0, out, 0};
    CHECK(invoke(create, 3, create_args) == 0);
    uint32_t ds = rd32(out);
    CHECK(ds);

    /* Both names dispatch to the same implementation; compare behavior. */
    uint32_t out2 = ghalloc(4, 1);
    uint32_t ordinal_args[] = {0, out2, 0};
    CHECK(invoke(ordinal, 3, ordinal_args) == 0 && rd32(out2) && rd32(out2) != ds);

    char backend[256];
    hle_al_brief(backend, sizeof backend);
    fprintf(stderr, "audio fixture backend: %s\n", backend);
    CHECK(strstr(backend, "SDL2"));

    /* --- secondary buffer through the real COM vtable --- */
    uint32_t vtable = rd32(ds);
    uint32_t bytes = 48000 * 4 / 10;             /* 100 ms, 48 kHz stereo s16 */
    uint32_t wfx = ghalloc(18, 1);
    wr16(wfx + 0, 1);                            /* WAVE_FORMAT_PCM */
    wr16(wfx + 2, 2);
    wr32(wfx + 4, 48000);
    wr32(wfx + 8, 48000 * 4);
    wr16(wfx + 12, 4);
    wr16(wfx + 14, 16);
    uint32_t desc = ghalloc(36, 1);
    wr32(desc + 0, 36);
    wr32(desc + 4, 0);
    wr32(desc + 8, bytes);
    wr32(desc + 16, wfx);
    uint32_t slot = ghalloc(4, 1);
    uint32_t create_buf[] = {ds, desc, slot, 0};
    CHECK(rt_call(&g_cpu, rd32(vtable + 12), 4, create_buf) == 0);
    uint32_t buffer = rd32(slot);
    CHECK(buffer);
    uint32_t bvt = rd32(buffer);

    uint32_t p1 = ghalloc(4, 1), n1 = ghalloc(4, 1), p2 = ghalloc(4, 1), n2 = ghalloc(4, 1);
    uint32_t lock_args[] = {buffer, 0, bytes, p1, n1, p2, n2, 2 /* DSBLOCK_ENTIREBUFFER */};
    CHECK(rt_call(&g_cpu, rd32(bvt + 11 * 4), 8, lock_args) == 0);
    CHECK(rd32(n1) > 0);
    fill_sine(rd32(p1), rd32(n1));
    uint32_t unlock_args[] = {buffer, rd32(p1), rd32(n1), 0, 0};
    CHECK(rt_call(&g_cpu, rd32(bvt + 19 * 4), 5, unlock_args) == 0);

    uint32_t play_args[] = {buffer, 0, 0, 1 /* looping */};
    CHECK(rt_call(&g_cpu, rd32(bvt + 12 * 4), 4, play_args) == 0);

    /* The SDL device thread pulls the mixer; the buffer cursor must advance. */
    uint32_t pos = ghalloc(8, 1);
    uint32_t cursor = 0;
    for (int i = 0; i < 25 && !cursor; ++i) {
        struct timespec wait = {0, 20000000};
        nanosleep(&wait, NULL);
        uint32_t pos_args[] = {buffer, pos, pos + 4};
        CHECK(rt_call(&g_cpu, rd32(bvt + 4 * 4), 3, pos_args) == 0);
        cursor = rd32(pos);
    }
    fprintf(stderr, "audio fixture DirectSound play cursor: %u\n", cursor);
    CHECK(cursor > 0);

    /* --- the engine's OpenAL path reaches the same device --- */
    uint32_t oname = gstrdup("OpenAL32.dll");
    uint32_t openal = kernel("LoadLibraryA", 1, &oname);
    CHECK(openal && openal == hle_al_module());
    uint32_t alc_open = proc(openal, "alcOpenDevice", 0);
    CHECK(alc_open);
    uint32_t dev_args[] = {0};
    uint32_t dev = rt_call(&g_cpu, alc_open, 1, dev_args);
    CHECK(dev);

    hle_al_report();
    fprintf(stderr, "PASS audio: DSOUND.DLL dynamic path, SDL2 device, OpenAL device\n");
    return 0;
}
