#include "physx_probe.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static GuestFn original[2];
static const char *const names[]={"NxCreatePhysicsSDK","NxCreatePhysicsSDKWithID"};

static void call_observed(CPU *cpu, unsigned index) {
    original[index](cpu);
    if (cpu->eax) fprintf(stderr,"[physx] %s: SDK created at %08x\n",names[index],cpu->eax);
    else fprintf(stderr,"[physx] %s returned NULL\n",names[index]);
}
static void observed_sdk(CPU *cpu) { call_observed(cpu,0); }
static void observed_sdk_with_id(CPU *cpu) { call_observed(cpu,1); }

int physx_probe_install(Module *loader) {
    if (!loader->nfuncs || original[0] || original[1]) return 0;
    GuestFn wrappers[]={observed_sdk,observed_sdk_with_id};
    uint32_t addresses[]={rt_find_export(loader,names[0]),rt_find_export(loader,names[1])};
    if ((!addresses[0] && !addresses[1]) || (addresses[0] && addresses[0]==addresses[1])) return 0;
    FuncEntry *table=malloc(sizeof(*table)*loader->nfuncs);
    if (!table) return 0;
    memcpy(table,loader->funcs,sizeof(*table)*loader->nfuncs);
    GuestFn saved[2]={0};
    for (unsigned i=0;i<loader->nfuncs;i++) for (unsigned n=0;n<2;n++) {
        if (addresses[n] && table[i].va==addresses[n]) {
            saved[n]=table[i].fn;
            table[i].fn=wrappers[n];
        }
    }
    if ((addresses[0] && !saved[0]) || (addresses[1] && !saved[1])) { free(table); return 0; }
    original[0]=saved[0]; original[1]=saved[1];
    loader->funcs=table;
    return 1;
}
