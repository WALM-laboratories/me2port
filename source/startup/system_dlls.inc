/* Included in the loader adapter. System HLE modules share the ordinary
 * runtime and loader registries; their named exports point at HLE thunks. */
#include "compat_guest.h"

static int register_system_module(Module *module, const char *path, ExportEntry *exports) {
    for (ExportEntry *e=exports; e->name; ++e) {
        e->va=hle_resolve_impl(module->name,e->name);
        if (!e->va) return 0;
    }
    if (g_nreg == sizeof g_reg / sizeof *g_reg) return 0;
    module->exports=exports;
    if (!me2_register_hle_image(module)) return 0;
    hle_register_module(module,path);
    /* Built-in HLE modules have process lifetime and no guest DllMain to invoke. */
    g_reg[g_nreg-1].attached=1;
    g_reg[g_nreg-1].system_hle=1;
    return 1;
}

int me2_register_system_modules(void) {
    static ExportEntry nt_exports[]={{"NtQueryInformationThread",0},{"RtlUnwind",0},{0}};
    static Module ntdll={.name="ntdll.dll",.size=4096};
    /* Bink loads DSOUND.DLL and looks up DirectSoundCreate itself (binkw32
     * 13511c5c); the engine also imports the ordinals. The mixer lives in
     * hle_al.c, so expose the same module through the loader like ntdll. */
    static ExportEntry ds_exports[]={{"#1",0},{"#11",0},{"DirectSoundCreate",0},{"DirectSoundCreate8",0},{0}};
    static Module dsound={.name="dsound.dll",.size=4096};
    if (!register_system_module(&ntdll,"C:\\Windows\\System32\\ntdll.dll",nt_exports)) return 0;
    return register_system_module(&dsound,"C:\\Windows\\System32\\dsound.dll",ds_exports);
}

static int system_module_name_matches(const char *requested, const char *path) {
    const char *name=base_name(requested);
    const char *expected=base_name(path);
    /* An explicit path must identify the registered guest image. Accept the
       DOS separators already recognized by the loader. */
    if (name != requested) {
        if (name-requested != expected-path) return 0;
        for (size_t i=0; i<(size_t)(name-requested); ++i) {
            if (requested[i]=='/' && path[i]=='\\') continue;
            if (strncasecmp(requested+i,path+i,1)) return 0;
        }
    }
    size_t stem=strlen(expected)-4;
    return !strcasecmp(name,expected) || (strlen(name)==stem && !strncasecmp(name,expected,stem));
}
