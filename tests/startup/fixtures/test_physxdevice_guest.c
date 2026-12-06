/* Exercise lazy loading against the runner's manifest and adapted runtime. */
#define main physxdevice_unused_runner_main
#include "runner.c"
#undef main

#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "PhysXDevice: line %d: %s\n", __LINE__, #expr); return 1; } \
} while (0)

static uint32_t device_entry;
static unsigned process_attaches;

/* Count only process attach calls to PhysXDevice, then execute the real entry. */
uint32_t __real_rt_call(CPU *cpu, uint32_t target, int nargs, const uint32_t *args);
uint32_t __wrap_rt_call(CPU *cpu, uint32_t target, int nargs, const uint32_t *args) {
    if (target == device_entry && nargs == 3 && args[1] == 1) ++process_attaches;
    return __real_rt_call(cpu, target, nargs, args);
}

static uint32_t guest_string(const char *text) {
    size_t size = strlen(text) + 1;
    uint32_t addr = ghalloc(size, 1);
    memcpy(M + addr, text, size);
    return addr;
}

static uint32_t load(const char *path) {
    uint32_t arg = guest_string(path);
    return hle_call("kernel32.dll", "LoadLibraryA", 1, &arg);
}

static uint32_t get_proc(uint32_t handle, const char *name, uint32_t ordinal) {
    uint32_t args[] = {handle, name ? guest_string(name) : ordinal};
    return hle_call("kernel32.dll", "GetProcAddress", 2, args);
}

/* rt_call repairs ESP itself, so enter like an x86 cdecl caller instead. */
static int call_cdecl(uint32_t target, unsigned argc, const uint32_t *args, uint32_t *ret) {
    CPU *cpu = rt_cur();
    uint32_t sp = cpu->esp, sentinel = 0xfeedc0de;
    push32(cpu, sentinel);
    for (unsigned i = argc; i > 0; --i) push32(cpu, args[i-1]);
    push32(cpu, 0xfffffff0);
    dispatch_call(cpu, target);
    CHECK(cpu->esp == sp - 4 * (argc + 1));
    cpu->esp += 4 * argc;
    CHECK(pop32(cpu) == sentinel);
    CHECK(cpu->esp == sp);
    *ret = cpu->eax;
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    const char *name = "PhysXDevice.dll";
    const uint32_t base = 0x13700000;
    StartupModule *device = NULL;
    startup_modules(modules);
    for (unsigned i = 0; i < STARTUP_MODULES; ++i)
        if (!strcmp(modules[i].module.name, name)) device = &modules[i];
    if (!device) {
        fprintf(stderr, "%s missing from startup manifest\n", name);
        return 1;
    }
    CHECK(device->module.base == base && device->module.nimports == 73);
    device_entry = device->module.entry;
    CHECK(device_entry != 0);
    startup_events_fd(fileno(stdout));
    Launch launch = {.game=argv[1], .images=argv[2], .docs=argv[3]};
    CHECK(prepare_guest(&launch) == 0);
    CHECK(process_attaches == 0);
    CHECK(load(name) == base);
    CHECK(process_attaches == 1);
    CHECK(load("c:\\mAsSeFfEcT2\\bInArIeS\\pHySxDeViCe.DlL") == base);
    CHECK(process_attaches == 1);
    uint32_t err = get_proc(base, "physxDevErrorString", 0), ret;
    CHECK(err == 0x1370e610 && get_proc(base, NULL, 2) == err);
    CHECK(get_proc(base, "PhysXDeviceUnknownExport", 0) == 0);
    uint32_t code = 0; /* switch case 0 in shipped physxDevErrorString */
    CHECK(call_cdecl(err, 1, &code, &ret) == 0);
    CHECK(ret >= base && ret - base <= device->module.size - sizeof("No error"));
    CHECK(memcmp(M + ret, "No error", sizeof("No error")) == 0);

    /* PhysXCore requests these five by name. Exercise the headless/no-CUDA
       path and argument validation without requiring GPU hardware. */
    static const struct {
        const char *name;
        uint32_t addr;
        unsigned argc;
        uint32_t args[2], result;
    } calls[] = {
        {"physxDevInit",           0x1370e7f0, 0, {0, 0}, 0},
        {"physxDevGet",            0x1370e680, 1, {0, 0}, 2},
        {"physxDevGetCudaOrdinal", 0x1370e9d0, 2, {0, 0}, 2},
        {"physxDevGetHwSelection", 0x1370e8c0, 2, {0, 0}, 1},
        {"physxDevClose",          0x1370e7d0, 0, {0, 0}, 0},
    };
    for (unsigned i = 0; i < sizeof(calls)/sizeof(calls[0]); ++i) {
        uint32_t addr = get_proc(base, calls[i].name, 0);
        CHECK(addr == calls[i].addr);
        CHECK(call_cdecl(addr, calls[i].argc, calls[i].args, &ret) == 0);
        if (ret != calls[i].result) {
            fprintf(stderr, "%s returned %u, expected %u\n", calls[i].name, ret, calls[i].result);
            return 1;
        }
        printf("%s -> %08x, returned %u\n", calls[i].name, addr, ret);
    }

    /* Also execute the real Core callers with writable outputs: the small
       argument probes above don't exercise the no-driver fallback paths. */
    uint32_t buf = ghalloc(256, 1);
    memset(M + buf, 0, 256);
    uint32_t selection[] = {buf, 256};
    CHECK(call_cdecl(0x1221c040, 2, selection, &ret) == 0 && ret == 1);
    uint32_t ordinal = ghalloc(4, 1);
    wr32(ordinal, UINT32_MAX);
    CHECK(call_cdecl(0x1221c080, 1, &ordinal, &ret) == 0 && ret == 0);
    CHECK(process_attaches == 1);
    puts("PhysXCore hardware selection and CUDA ordinal fallback passed");
    return 0;
}
