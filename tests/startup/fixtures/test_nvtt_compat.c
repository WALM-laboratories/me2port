/* Headless: test_nvtt_compat <compat-images> <crt-images> <observer.bin>. */
#include "nvtt_bink_guest.h"

DECLARE_GUEST(crt);
DECLARE_GUEST(cpp);
DECLARE_GUEST(cudart);
DECLARE_GUEST(nvtt);

static uint32_t output_handler, error_handler;
static const unsigned dims[] = {8, 4, 2, 1}, sizes[] = {32, 8, 8, 8};
static const uint32_t colors[] = {0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffffff};
static struct {
    unsigned total, begins, writes, remaining, error;
    int header, reject;
    unsigned char bytes[184];
} capture;

static void reset(int header, int reject) {
    memset(&capture, 0, sizeof capture);
    capture.header = header;
    capture.reject = reject;
}

static void unexpected_delete(CPU *c) { (void)c; CHECK(0 && "NVTT deleted a caller-owned handler"); }

static void begin_image(CPU *c) {
    unsigned i = capture.begins;
    CHECK(c->ecx == output_handler && !capture.remaining && i < 4);
    CHECK(fixture_arg(c, 0) == sizes[i] && fixture_arg(c, 1) == dims[i] && fixture_arg(c, 2) == dims[i]);
    CHECK(fixture_arg(c, 3) == 1 && fixture_arg(c, 4) == 0 && fixture_arg(c, 5) == i);
    CHECK(!capture.header || capture.total >= 128);
    capture.remaining = sizes[i];
    capture.begins++;
    c->esp += 28;
}

static void write_data(CPU *c) {
    unsigned p = fixture_arg(c, 0), n = fixture_arg(c, 1);
    CHECK(c->ecx == output_handler && n && n <= sizeof(capture.bytes) - capture.total);
    CHECK(p >= 0x10000 && (uint64_t)p + n <= 0x80000000u);
    if (capture.header && !capture.total) {
        CHECK(!capture.begins && n == 128 && !memcmp(M + p, "DDS ", 4));
    } else {
        CHECK(capture.begins && n <= capture.remaining);
        capture.remaining -= n;
    }
    memcpy(capture.bytes + capture.total, M + p, n);
    capture.total += n;
    capture.writes++;
    c->eax = !capture.reject;
    c->esp += 12;
}

static void report_error(CPU *c) {
    CHECK(c->ecx == error_handler && !capture.error);
    capture.error = fixture_arg(c, 0);
    CHECK(capture.error == (capture.reject ? 5u : 1u));
    c->esp += 8;
}

static uint32_t u32(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static unsigned component(unsigned endpoint, unsigned channel) {
    static const unsigned shift[] = {11, 5, 0}, max[] = {31, 63, 31};
    unsigned n = max[channel];
    return (((endpoint >> shift[channel]) & n) * 255 + n / 2) / n;
}

static void check_bc1(const unsigned char *payload) {
    for (unsigned i = 0; i < 4; ++i) {
        unsigned w = dims[i];
        for (unsigned y = 0; y < w; ++y) for (unsigned x = 0; x < w; ++x) {
            unsigned block = (y / 4) * ((w + 3) / 4) + x / 4;
            uint32_t endpoints = u32(payload + block * 8);
            unsigned a = endpoints & 0xffff, b = endpoints >> 16;
            unsigned selector = (u32(payload + block * 8 + 4) >> (2 * ((y % 4) * 4 + x % 4))) & 3;
            CHECK(a > b || selector != 3); /* none of the input pixels is transparent */
            uint32_t expected = colors[i ? i - 1 : (y / 4) * 2 + x / 4];
            for (unsigned ch = 0; ch < 3; ++ch) {
                unsigned x0 = component(a, ch), x1 = component(b, ch);
                unsigned pal[] = {x0, x1, a > b ? (2*x0+x1)/3 : (x0+x1)/2, (x0+2*x1)/3};
                int want = (expected >> (16 - 8 * ch)) & 255;
                CHECK(abs((int)pal[selector] - want) <= 8);
            }
        }
        payload += sizes[i];
    }
}

#define NV(name, self, ...) GUEST_CALL(nv, name, self, __VA_ARGS__)
#define PROCESS "?process@Compressor@nvtt@@QBE_NABUInputOptions@2@ABUCompressionOptions@2@ABUOutputOptions@2@@Z"
#define HEADER "?setOutputHeader@OutputOptions@nvtt@@QAEX_N@Z"
#define LAYOUT "?setTextureLayout@InputOptions@nvtt@@QAEXW4TextureType@2@HHH@Z"
#define CUDA_SET "?enableCudaAcceleration@Compressor@nvtt@@QAEX_N@Z"
#define CUDA_GET "?isCudaAccelerationEnabled@Compressor@nvtt@@QBE_NXZ"

#ifndef TASK5_ATTACHED_RUNNER
int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "usage: %s <compat-images> <crt-images> <observer.bin>\n", argv[0]);
        return 2;
    }
    rt_init();
    Module a = GUEST_MODULE(crt, "msvcr80.dll"), b = GUEST_MODULE(cpp, "msvcp80.dll");
    Module c = GUEST_MODULE(cudart, "cudart.dll"), local_nv = GUEST_MODULE(nvtt, "nvtt.dll");
    Module *nv = &local_nv;
    fixture_load(&a, argv[2], "crt", crt_image_crc);
    fixture_load(&b, argv[2], "cpp", cpp_image_crc);
    fixture_load(&c, argv[1], "cudart", cudart_image_crc);
    fixture_load(nv, argv[1], "nvtt", nvtt_image_crc);
    const char *observer_image = argv[3];
#else
static int nvtt_after_attach(Module *nv, const char *observer_image) {
#endif
    static const FuncEntry funcs[] = {{0x13300000, unexpected_delete, 0}, {0x13300004, begin_image, 0},
                                     {0x13300008, write_data, 0}, {0x1330000c, report_error, 0}};
    Module hooks = {.name="nvtt-observer", .base=0x13300000, .size=16, .funcs=funcs, .nfuncs=4};
    CHECK(!rt_module_at(hooks.base));
    rt_load_module(&hooks, observer_image);
    output_handler = fixture_alloc(8);
    error_handler = fixture_alloc(8);
    uint32_t out_vt = fixture_alloc(12), err_vt = fixture_alloc(8);
    wr32(output_handler, out_vt); wr32(error_handler, err_vt);
    wr32(output_handler + 4, 0xdeadbeef); wr32(error_handler + 4, 0xfeedcafe);
    wr32(out_vt, funcs[0].va); wr32(out_vt + 4, funcs[1].va); wr32(out_vt + 8, funcs[2].va);
    wr32(err_vt, funcs[0].va); wr32(err_vt + 4, funcs[3].va);

    const char *names[] = {"InputOptions", "CompressionOptions", "OutputOptions", "Compressor"};
    uint32_t obj[4];
    for (unsigned i = 0; i < 4; ++i) {
        char name[80];
        snprintf(name, sizeof name, "??0%s@nvtt@@QAE@XZ", names[i]);
        obj[i] = fixture_alloc(16);
        CHECK(NV(name, obj[i]) == obj[i]);
    }
    uint32_t in = obj[0], opt = obj[1], out = obj[2], cp = obj[3];
    NV(CUDA_SET, cp, 0);
    CHECK(!(NV(CUDA_GET, cp) & 255));
    NV("?setOutputHandler@OutputOptions@nvtt@@QAEXPAUOutputHandler@2@@Z", out, output_handler);
    NV("?setErrorHandler@OutputOptions@nvtt@@QAEXPAUErrorHandler@2@@Z", out, error_handler);
    NV(LAYOUT, in, 0, 8, 8, 1);
    NV("?setMipmapGeneration@InputOptions@nvtt@@QAEX_NH@Z", in, 1, -1);
    NV("?setFormat@InputOptions@nvtt@@QAEXW4InputFormat@2@@Z", in, 0);
    NV("?setFormat@CompressionOptions@nvtt@@QAEXW4Format@2@@Z", opt, 1);
    /* Exercise the remaining EXE setter ABIs with a neutral color configuration. */
    NV("?setWrapMode@InputOptions@nvtt@@QAEXW4WrapMode@2@@Z", in, 0);
    NV("?setAlphaMode@InputOptions@nvtt@@QAEXW4AlphaMode@2@@Z", in, 0);
    NV("?setNormalMap@InputOptions@nvtt@@QAEX_N@Z", in, 0);
    NV("?setConvertToNormalMap@InputOptions@nvtt@@QAEX_N@Z", in, 0);
    NV("?setNormalizeMipmaps@InputOptions@nvtt@@QAEX_N@Z", in, 0);
    NV("?setGamma@InputOptions@nvtt@@QAEXMM@Z", in, 0x3f800000u, 0x3f800000u);
    NV("?setQuality@CompressionOptions@nvtt@@QAEXW4Quality@2@@Z", opt, 1);
    NV("?setColorWeights@CompressionOptions@nvtt@@QAEXMMMM@Z", opt,
       0x3f800000u, 0x3f800000u, 0x3f800000u, 0x3f800000u);
    for (unsigned i = 0; i < 4; ++i) {
        unsigned w = dims[i];
        uint32_t pixels = fixture_alloc(w * w * 4);
        for (unsigned y = 0; y < w; ++y) for (unsigned x = 0; x < w; ++x)
            wr32(pixels + 4 * (y*w+x), colors[i ? i - 1 : (y / 4) * 2 + x / 4]);
        CHECK(NV("?setMipmapData@InputOptions@nvtt@@QAE_NPBXHHHHH@Z", in, pixels, w, w, 1, 0, i) & 255);
        memset(M + pixels, 0, w * w * 4); /* distinguish copy from borrowed input */
    }

    reset(1, 0);
    NV(HEADER, out, 1);
    CHECK(NV(PROCESS, cp, in, opt, out) & 255);
    CHECK(capture.total == 184 && capture.begins == 4 && !capture.remaining && !capture.error);
    const unsigned char *dds = capture.bytes;
    CHECK(u32(dds + 4) == 124 && u32(dds + 12) == 8 && u32(dds + 16) == 8 && u32(dds + 28) == 4);
    CHECK(u32(dds + 76) == 32 && !memcmp(dds + 84, "DXT1", 4));
    check_bc1(dds + 128);
    unsigned char bc1[56];
    memcpy(bc1, dds + 128, sizeof bc1);

    /* No driver module is registered in this fixture; opting in must still use CPU. */
    NV(CUDA_SET, cp, 1);
    CHECK(!(NV(CUDA_GET, cp) & 255));
    reset(0, 0);
    NV(HEADER, out, 0);
    CHECK(NV(PROCESS, cp, in, opt, out) & 255);
    CHECK(capture.total == 56 && capture.begins == 4 && !capture.remaining && !capture.error);
    CHECK(!memcmp(capture.bytes, bc1, sizeof bc1));

    reset(1, 1);
    NV(HEADER, out, 1);
    CHECK(!(NV(PROCESS, cp, in, opt, out) & 255));
    CHECK(capture.error == 5 && capture.total == 128 && capture.writes == 1 && !capture.begins);
    reset(0, 0);
    NV(HEADER, out, 0);
    NV(LAYOUT, in, 0, 8, 8, 1);
    CHECK(!(NV(PROCESS, cp, in, opt, out) & 255));
    CHECK(capture.error == 1 && capture.begins == 1 && !capture.total && !capture.writes);
    for (unsigned i = 4; i-- > 0;) {
        char name[80];
        snprintf(name, sizeof name, "??1%s@nvtt@@QAE@XZ", names[i]);
        NV(name, obj[i]);
    }
    CHECK(rd32(output_handler + 4) == 0xdeadbeef && rd32(error_handler + 4) == 0xfeedcafe);
    puts("PASS NVTT BC1 DDS, callbacks, and unsupported CUDA fallback");
    return 0;
}
