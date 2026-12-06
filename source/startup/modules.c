#include "modules.h"
#include <stdlib.h>

#define DECL(p) extern const FuncEntry p##_funcs[]; extern const unsigned p##_nfuncs; \
    extern const ImportEntry p##_imports[]; extern const unsigned p##_nimports; \
    extern const ExportEntry p##_exports[]; \
    extern const uint32_t p##_base,p##_image_size,p##_entry,p##_image_crc;

#define MOD(p,n) ((StartupModule){ \
    .module={.name=n,.base=p##_base,.size=p##_image_size,.entry=p##_entry, \
             .funcs=p##_funcs,.nfuncs=p##_nfuncs,.imports=p##_imports,.nimports=p##_nimports,.exports=p##_exports}, \
    .directory=#p,.winpath="C:\\MassEffect2\\Binaries\\" n,.crc=p##_image_crc })

#ifndef STARTUP_TEST
DECL(crt) DECL(cpp) DECL(pxcuda) DECL(pxc) DECL(pxcook) DECL(pxl) DECL(nxcook) DECL(pxext) DECL(umbra) DECL(me2)
DECL(physxdevice)
#ifdef STARTUP_MEDIA_COMPAT
DECL(cudart) DECL(nvtt) DECL(binkw32)
#endif
#else
static const FuncEntry test_funcs[]={{0}};
static const ImportEntry test_imports[]={{0}};
static const ExportEntry test_exports[]={{0}};
#endif

void startup_modules(StartupModule out[STARTUP_MODULES]) {
#ifndef STARTUP_TEST
    out[0]=MOD(crt,"msvcr80.dll");
    out[1]=MOD(cpp,"msvcp80.dll");
    out[STARTUP_PHYSX_CUDART]=MOD(pxcuda,"physxcudart_20.dll");
    out[STARTUP_PHYSX_CORE]=MOD(pxc,"PhysXCore.dll");
    out[STARTUP_PHYSX_CORE].winpath="C:\\MassEffect2\\Binaries\\v2.8.0\\PhysXCore.dll";
    out[STARTUP_PHYSX_COOKING]=MOD(pxcook,"PhysXCooking.dll");
    out[STARTUP_PHYSX_COOKING].winpath="C:\\MassEffect2\\Binaries\\v2.8.0\\PhysXCooking.dll";
    out[STARTUP_PHYSX_LOADER]=MOD(pxl,"PhysXLoader.dll");
    out[STARTUP_GAME_COOKING]=MOD(nxcook,"NxCooking.dll");
    out[STARTUP_GAME_PHYSX_EXTENSIONS]=MOD(pxext,"PhysXExtensions.dll");
    out[STARTUP_UMBRA]=MOD(umbra,"umbra.dll");
#ifdef STARTUP_MEDIA_COMPAT
    out[STARTUP_NVTT_CUDART]=MOD(cudart,"cudart.dll");
    out[STARTUP_NVTT]=MOD(nvtt,"nvtt.dll");
    out[STARTUP_BINK]=MOD(binkw32,"binkw32.dll");
#endif
    out[STARTUP_EXE]=MOD(me2,"MassEffect2.exe");
    out[STARTUP_PHYSX_DEVICE]=MOD(physxdevice,"PhysXDevice.dll");
#else
    const char *dirs[]={"crt","cpp","pxcuda","pxc","pxcook","pxl","nxcook","pxext","umbra","me2"};
    for (unsigned i=0;i<STARTUP_MODULES;i++) {
        uint32_t base=0x400000+i*0x1000;
        out[i]=(StartupModule){.module={.name=dirs[i],.base=base,.size=16,.entry=base,
                               .funcs=test_funcs,.imports=test_imports,.exports=test_exports},
                               .directory=dirs[i],.winpath=dirs[i],.crc=0xecbb4b55u};
    }
    const char *overlap=getenv("ME2_TEST_OVERLAP");
    if (overlap && *overlap=='1') {
        out[0].module.size=0x2000;
        out[1].module.size=0x2000;
    }
    if (overlap && *overlap=='2')
        out[STARTUP_PHYSX_CORE].module.base=out[STARTUP_PHYSX_CORE].module.entry=out[STARTUP_CPP].module.base;
    if (overlap && *overlap=='3')
        out[STARTUP_PHYSX_CORE].module.base=out[STARTUP_PHYSX_CORE].module.entry=0x20000000;
#endif
}
