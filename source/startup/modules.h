#ifndef ME2_STARTUP_MODULES_H
#define ME2_STARTUP_MODULES_H
#include "rt.h"

enum { STARTUP_CRT, STARTUP_CPP, STARTUP_PHYSX_CUDART, STARTUP_PHYSX_CORE, STARTUP_PHYSX_COOKING, STARTUP_PHYSX_LOADER,
       STARTUP_GAME_COOKING, STARTUP_GAME_PHYSX_EXTENSIONS, STARTUP_UMBRA,
#if defined(STARTUP_MEDIA_COMPAT) && !defined(STARTUP_TEST)
       STARTUP_NVTT_CUDART, STARTUP_NVTT, STARTUP_BINK,
#endif
       STARTUP_EXE,
#ifndef STARTUP_TEST
       STARTUP_PHYSX_DEVICE,
#endif
       STARTUP_MODULES };
typedef struct {
    Module module;
    const char *directory;
    const char *winpath;
    uint32_t crc;
} StartupModule;

void startup_modules(StartupModule out[STARTUP_MODULES]);

#endif
