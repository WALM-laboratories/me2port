#ifndef ME2_PHYSX_PROBE_H
#define ME2_PHYSX_PROBE_H
#include "rt.h"

/* Invoked once before the loader is registered. Traced table lives as long as the process. */
int physx_probe_install(Module *loader);
#endif
