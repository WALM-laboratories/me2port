#ifndef NVTT_BINK_GUEST_H
#define NVTT_BINK_GUEST_H

#include "hle.h"
#include "rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } \
} while (0)

#define DECLARE_GUEST(p) \
    extern const FuncEntry p##_funcs[]; \
    extern const ImportEntry p##_imports[]; \
    extern const ExportEntry p##_exports[]; \
    extern const unsigned p##_nfuncs, p##_nimports; \
    extern const uint32_t p##_base, p##_entry, p##_image_size, p##_image_crc

#define GUEST_MODULE(p, dll) {dll, p##_base, p##_image_size, p##_entry, \
    p##_funcs, p##_nfuncs, p##_imports, p##_nimports, p##_exports}

static inline void fixture_load(Module *m, const char *images, const char *prefix, uint32_t crc) {
    char image[4096], registered[128];
    CHECK((unsigned)snprintf(image, sizeof image, "%s/%s/image.bin", images, prefix) < sizeof image);
    CHECK((unsigned)snprintf(registered, sizeof registered, "C:\\MassEffect2\\Binaries\\%s", m->name) < sizeof registered);
    rt_expect_image_crc(crc);
    rt_load_module(m, image);
    hle_register_module(m, registered);
    CHECK(hle_dll_attach(m) == 1);
}

static inline uint32_t fixture_call(Module *m, const char *name, uint32_t ecx,
                                    unsigned count, const uint32_t *args) {
    uint32_t target = rt_find_export(m, name), sp = g_cpu.esp;
    if (!target) fprintf(stderr, "missing guest export %s!%s\n", m->name, name);
    CHECK(target);
    g_cpu.ecx = ecx;
    while (count) push32(&g_cpu, args[--count]);
    push32(&g_cpu, 0xfffffff0u);
    dispatch_call(&g_cpu, target);
    if (g_cpu.esp != sp) fprintf(stderr, "guest stack imbalance in %s\n", name);
    CHECK(g_cpu.esp == sp); /* rt_call would hide cdecl cleanup here */
    return g_cpu.eax;
}

#define GUEST_CALL(m, name, ecx, ...) fixture_call(m, name, ecx, \
    sizeof((uint32_t[]){0, __VA_ARGS__}) / sizeof(uint32_t) - 1, (uint32_t[]){0, __VA_ARGS__} + 1)

static inline uint32_t fixture_alloc(unsigned bytes) {
    uint32_t p = ghalloc(bytes, 1);
    CHECK(p);
    memset(M + p, 0, bytes);
    return p;
}

static inline unsigned fixture_arg(CPU *c, unsigned index) {
    return rd32(c->esp + 4 + 4 * index);
}

#endif
