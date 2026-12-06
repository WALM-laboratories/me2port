/* Exercise the real startup path headlessly, never call the game entry point. */
#define main task5_unused_runner_main
#include "../../../source/startup/runner.c"
#undef main

static const struct { uint32_t slot; const char *dll, *name; uint32_t rva; } rows[] = {
#include "task5_iat_rows.inc"
};

int main(int argc, char **argv) {
    if (argc != 5 || (strcmp(argv[4], "audit") && strcmp(argv[4], "attach"))) return 2;
    bool audit = !strcmp(argv[4], "audit");
    startup_events_fd(fileno(stdout));
    Launch launch = {.game=argv[1], .images=argv[2], .docs=argv[3], .audit=audit};
    if (prepare_guest(&launch)) return 3;
    Module *exe = rt_module_by_name("MassEffect2.exe");
    if (!exe) return 4;
    unsigned nvtt=0, bink=0, scoped=0, failed=0, observed=0;
    for (unsigned j=0;j<exe->nimports;j++) {
        const ImportEntry *im=&exe->imports[j];
        if (!strcasecmp(im->dll,"nvtt.dll") || !strcasecmp(im->dll,"binkw32.dll")) observed++;
    }
    for (unsigned i=0;i<sizeof(rows)/sizeof(rows[0]);i++) {
        bool nv = !strcmp(rows[i].dll,"nvtt.dll");
        if (nv) nvtt++; else bink++;
        if (nv || !strcmp(rows[i].name,"_BinkSetPan@12")) scoped++;
        Module *provider = rt_module_by_name(rows[i].dll);
        uint32_t target = rd32(rows[i].slot), expected = rows[i].rva + (nv ? 0x13400000 : 0x13500000);
        bool import_match = false, function_match = false;
        for (unsigned j=0;j<exe->nimports;j++) {
            const ImportEntry *im=&exe->imports[j];
            if (im->slot==rows[i].slot && !strcasecmp(im->dll,rows[i].dll) && !strcmp(im->name,rows[i].name)) import_match=true;
        }
        if (provider) for (unsigned j=0;j<provider->nfuncs;j++)
            if (provider->funcs[j].va==expected && provider->funcs[j].fn) function_match=true;
        if (!provider || !import_match || !function_match || target!=expected || rt_module_at(target)!=provider ||
            rt_find_export(provider,rows[i].name)!=expected) {
            fprintf(stderr,"unbound %08x %s!%s got %08x expected %08x\n", rows[i].slot, rows[i].dll, rows[i].name, target, expected);
            failed++;
        } else printf("IAT %08x %s!%s -> %08x\n", rows[i].slot, rows[i].dll, rows[i].name, target);
    }
    printf("scoped=%u NVTT=%u Bink=%u EXE-observed=%u failed=%u mode=%s\n", scoped,nvtt,bink,observed,failed,argv[4]);
    return scoped!=26 || nvtt!=25 || bink!=19 || observed!=44 || failed;
}
