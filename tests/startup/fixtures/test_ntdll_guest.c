#define main unused_runner_main
#include "runner.c"
#undef main

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "ntdll fixture:%d: %s\n", __LINE__, #expr); exit(1); \
} } while (0)

static const uint32_t sentinel = 0x5a5a1234;
static uint32_t query_entry;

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

static void check_query(uint32_t tid) {
    uint32_t p = ghalloc(64, 1);
    uint32_t args[] = {kernel("GetCurrentThread", 0, NULL), 0, p+4, 28, p+36};
    CPU *c = rt_cur();
    uint32_t mask[] = {UINT32_MAX, p+48, p+52};
    CHECK(args[0] == 0xfffffffe);
    CHECK(kernel("GetCurrentThreadId", 0, NULL) == tid);
    CHECK(kernel("GetProcessAffinityMask", 3, mask));
    wr32(p, sentinel);
    wr32(p+32, sentinel);
    wr32(p+36, sentinel);
    wr32(p+40, sentinel);
    kernel("SetLastError", 1, &sentinel);
    CHECK(invoke(query_entry, 5, args) == 0);
    CHECK(rd32(p+4) == 0x103);
    CHECK(rd32(p+8) == c->fs_base && rd32(rd32(p+8)+0x18) == c->fs_base);
    CHECK(rd32(p+12) == kernel("GetCurrentProcessId", 0, NULL));
    CHECK(rd32(p+16) == tid);
    CHECK(rd32(p+20) && rd32(p+20) == rd32(p+48));
    CHECK(rd32(p+24) == 8 && rd32(p+28) == 0);
    CHECK(rd32(p+36) == 28);
    CHECK(rd32(p) == sentinel && rd32(p+32) == sentinel && rd32(p+40) == sentinel);
    CHECK(kernel("GetLastError", 0, NULL) == sentinel);

    args[4] = 0;
    CHECK(invoke(query_entry, 5, args) == 0);
    args[4] = p+36;
    wr32(p+28, sentinel);
    args[3] = 27;
    CHECK(invoke(query_entry, 5, args) == 0);
    CHECK(rd32(p+28) == 0x5a000000 && rd32(p+36) == 27 && rd32(p+32) == sentinel);
    args[3] = 29;
    CHECK(invoke(query_entry, 5, args) == 0);
    CHECK(rd32(p+28) == 0 && rd32(p+36) == 28 && rd32(p+32) == sentinel);

    uint32_t priority[] = {args[0], 2};
    CHECK(kernel("SetThreadPriority", 2, priority));
    CHECK(kernel("GetThreadPriority", 1, priority) == 2);
    args[3] = 28;
    CHECK(invoke(query_entry, 5, args) == 0);
    CHECK(rd32(p+24) == 10 && rd32(p+28) == 2);
    priority[1] = 0;
    CHECK(kernel("SetThreadPriority", 2, priority));

    struct { uint32_t handle, cls, length, status; } failures[] = {
        {0xfffffffe, 0x7fffffff, 28, 0xc0000003},
        {0, 0, 28, 0xc0000008},
    };
    args[4] = p+36;
    for (unsigned i = 0; i < sizeof failures / sizeof *failures; ++i) {
        args[0] = failures[i].handle;
        args[1] = failures[i].cls;
        args[3] = failures[i].length;
        wr32(p+4, sentinel);
        wr32(p+36, sentinel);
        CHECK(invoke(query_entry, 5, args) == failures[i].status);
        CHECK(rd32(p+4) == sentinel && rd32(p+36) == sentinel);
        CHECK(kernel("GetLastError", 0, NULL) == sentinel);
    }
    uint32_t bad_output[] = {0, 0xfffffff0, 0x97000000};
    args[0] = 0xfffffffe;
    for (unsigned i = 0; i < sizeof bad_output / sizeof *bad_output; ++i) {
        args[2] = bad_output[i];
        CHECK(invoke(query_entry, 5, args) == 0xc0000005);
        CHECK(rd32(p+4) == sentinel && rd32(p+36) == sentinel);
    }
    args[2] = p+4;
    args[4] = 0xffffffff;
    CHECK(invoke(query_entry, 5, args) == 0xc0000005);
    CHECK(rd32(p+4) == 0x103 && rd32(p+36) == sentinel);
    CHECK(kernel("GetLastError", 0, NULL) == sentinel);
    ghfree(p);
}

static const uint32_t worker_entry = 0x35000100;
static const uint32_t profiling_callback = 0x35000200;
static const uint32_t return_after_terminate_entry = 0x35000300;
static const uint32_t explicit_exit_entry = 0x35000400;
static const uint32_t detach_dllmain_entry = 0x35000500;
static const uint32_t normal_exit_entry = 0x35000600;
static const uint32_t nested_dllmain_entry = 0x35001100;
static const uint32_t nested_dll_base = 0x35001000;
static pthread_barrier_t exit_barrier;
static pthread_barrier_t detach_barrier;
static _Thread_local int announce_detach_wait;
static uint32_t detach_tid, detach_event, detach_load_name;

int __real_pthread_cond_wait(pthread_cond_t *, pthread_mutex_t *);
int __wrap_pthread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *mutex) {
    if (announce_detach_wait) {
        announce_detach_wait = 0;
        /* This wrapper is reached under the kernel lock immediately before the
           guest wait releases it, so TerminateThread cannot beat wait entry. */
        int result = pthread_barrier_wait(&detach_barrier);
        CHECK(result == 0 || result == PTHREAD_BARRIER_SERIAL_THREAD);
        if (!detach_load_name) {
            /* Reacquire only after cancellation and SetEvent have both run. */
            CHECK(!pthread_mutex_unlock(mutex));
            result = pthread_barrier_wait(&detach_barrier);
            CHECK(result == 0 || result == PTHREAD_BARRIER_SERIAL_THREAD);
            return pthread_mutex_lock(mutex);
        }
    }
    return __real_pthread_cond_wait(cond,mutex);
}

static void synchronize_exit(void) {
    int result = pthread_barrier_wait(&exit_barrier);
    CHECK(result == 0 || result == PTHREAD_BARRIER_SERIAL_THREAD);
}

static void return_after_terminate(CPU *c) {
    synchronize_exit(); /* The worker is inside its entry function. */
    synchronize_exit(); /* The controller has called TerminateThread. */
    c->eax = sentinel;
    c->esp += 8;
}

static void explicit_exit(CPU *c) {
    uint32_t code = rd32(c->esp+4);
    kernel("ExitThread",1,&code);
    CHECK(0 && "ExitThread returned");
}

static void block_in_dllmain(void) {
    uint32_t args[] = {detach_event, UINT32_MAX};
    announce_detach_wait = 1;
    kernel("WaitForSingleObject",2,args);
    CHECK(0 && "cancelled DllMain returned from its wait");
}

static void detach_dllmain(CPU *c) {
    if (rd32(c->esp+8) == 3 && kernel("GetCurrentThreadId",0,NULL) == detach_tid) {
        if (detach_load_name) kernel("LoadLibraryA",1,&detach_load_name);
        else block_in_dllmain();
        CHECK(0 && "cancelled DLL_THREAD_DETACH resumed");
    }
    c->eax = 1;
    c->esp += 16;
}

static void nested_dllmain(CPU *c) {
    CHECK(rd32(c->esp+8) == 1); /* DLL_PROCESS_ATTACH */
    block_in_dllmain();
}

static void normal_exit(CPU *c) {
    c->eax = rd32(c->esp+4);
    c->esp += 8;
}

static void check_exit_status(uint32_t thread, uint32_t output, uint32_t expected) {
    uint32_t query[] = {thread, 0, output, 28, 0};
    uint32_t code[] = {thread, output+28};
    CHECK(invoke(query_entry, 5, query) == 0);
    CHECK(kernel("GetExitCodeThread", 2, code));
    fprintf(stderr,"Exit status for %08x: NT=%08x Win32=%08x (expected %08x)\n",
            thread,rd32(output),rd32(output+28),expected);
    CHECK(rd32(output) == expected && rd32(output+28) == expected);
}

static void check_terminate_before_return(void) {
    CHECK(!pthread_barrier_init(&exit_barrier,NULL,2));
    uint32_t output = ghalloc(32, 1);
    uint32_t create[] = {0, 0, return_after_terminate_entry, 0, 0, 0};
    uint32_t thread = kernel("CreateThread",6,create);
    CHECK(thread);
    synchronize_exit();
    check_exit_status(thread,output,0x103);
    uint32_t terminate[] = {thread, 0xdead4321};
    CHECK(kernel("TerminateThread",2,terminate));
    check_exit_status(thread,output,0xdead4321);
    terminate[1] = 0xbeef8765;
    CHECK(kernel("TerminateThread",2,terminate));
    check_exit_status(thread,output,0xdead4321);
    uint32_t wait[] = {thread, 0};
    CHECK(kernel("WaitForSingleObject",2,wait) == 258);
    synchronize_exit();
    wait[1] = 5000;
    CHECK(kernel("WaitForSingleObject",2,wait) == 0);
    check_exit_status(thread,output,0xdead4321);
    CHECK(kernel("CloseHandle",1,&thread));
    CHECK(!pthread_barrier_destroy(&exit_barrier));

    create[2] = explicit_exit_entry;
    create[3] = 0xaabbccdd;
    thread = kernel("CreateThread",6,create);
    CHECK(thread);
    wait[0] = thread;
    CHECK(kernel("WaitForSingleObject",2,wait) == 0);
    check_exit_status(thread,output,create[3]);
    CHECK(kernel("CloseHandle",1,&thread));
    ghfree(output);
}

static void check_terminate_during_detach(uint32_t module, bool nested) {
    CHECK(!pthread_barrier_init(&detach_barrier,NULL,2));
    uint32_t output = ghalloc(36, 1);
    uint32_t event_args[] = {0, 0, 0, 0};
    detach_event = kernel("CreateEventA",4,event_args);
    CHECK(detach_event);
    detach_load_name = nested ? gstrdup("ntdll-nested-fixture.dll") : 0;
    uint32_t create[] = {0, 0, nested ? normal_exit_entry : explicit_exit_entry, 0x12344321, 4, output+32};
    uint32_t thread = kernel("CreateThread",6,create);
    CHECK(thread);
    detach_tid = rd32(output+32);
    CHECK(kernel("ResumeThread",1,&thread) == 1);
    int result = pthread_barrier_wait(&detach_barrier);
    CHECK(result == 0 || result == PTHREAD_BARRIER_SERIAL_THREAD);
    uint32_t terminate[] = {thread, 0xabcdef98};
    check_exit_status(thread,output,0x103);
    CHECK(kernel("TerminateThread",2,terminate));
    if (!nested) {
        CHECK(kernel("SetEvent",1,&detach_event));
        result = pthread_barrier_wait(&detach_barrier);
        CHECK(result == 0 || result == PTHREAD_BARRIER_SERIAL_THREAD);
    }
    uint32_t wait[] = {thread, 3000};
    uint32_t waited = kernel("WaitForSingleObject",2,wait);
    fprintf(stderr,"Cancelled DLL_THREAD_DETACH wait: %u\n",waited);
    CHECK(waited == 0);
    if (!nested) {
        uint32_t event_wait[] = {detach_event, 0};
        CHECK(kernel("WaitForSingleObject",2,event_wait) == 0);
        CHECK(kernel("WaitForSingleObject",2,event_wait) == 258);
    }
    check_exit_status(thread,output,create[3]);
    uint32_t ntdll = gstrdup("ntdll.dll");
    CHECK(kernel("LoadLibraryA",1,&ntdll) == module);
    if (nested) {
        uint32_t wide_name = hle_wstr("ntdll-nested-fixture.dll");
        CHECK(!kernel("LoadLibraryA",1,&detach_load_name));
        CHECK(!kernel("GetModuleHandleA",1,&detach_load_name));
        CHECK(!kernel("GetModuleHandleW",1,&wide_name));
        CHECK(!proc(nested_dll_base, "FixtureExport", 0));
    }
    fprintf(stderr,"Loader progressed after DLL_THREAD_DETACH cancellation%s\n",
            nested ? " and rejected the interrupted nested process attach" : "");
    CHECK(kernel("CloseHandle",1,&thread) && kernel("CloseHandle",1,&detach_event));
    detach_tid = 0;
    CHECK(!pthread_barrier_destroy(&detach_barrier));
    ghfree(output);
}

static void guest_worker(CPU *c) {
    uint32_t out = rd32(c->esp+4);
    uint32_t tid = kernel("GetCurrentThreadId", 0, NULL);
    check_query(tid);
    wr32(out, tid);
    wr32(out+4, c->fs_base);
    c->eax = sentinel;
    c->esp += 8;
}

static unsigned consumed;
static void capture_profile(CPU *c) {
    uint32_t record = rd32(c->esp+16);
    fprintf(stderr,"Core profiling continuation %08x: record=%08x kind=%u\n",
            rd32(c->esp),record,rd32(c->esp+20));
    CHECK(rd32(c->esp+4) == sentinel);
    CHECK(rd32(c->esp+8) == 0x1234);
    CHECK((record & 0xff) == 10); /* The generated caller reads out+0x14 (Priority). */
    CHECK(record >> 16 == 0x5678);
    CHECK(rd32(c->esp+20) == consumed);
    ++consumed;
    c->esp += 4; /* cdecl callback */
}

static void check_core(uint32_t module) {
    uint32_t object = ghalloc(0x1000, 1);
    CPU *c = rt_cur();
    c->ecx = object;
    CHECK(invoke(0x121a4130, 0, NULL) == object);
    CHECK(rd32(object) == query_entry && rd32(object+4) == module);

    /* Enable the two real consumers' optional profiling callback. Capture
       the record only; neither their query target nor their IAT is replaced. */
    CHECK(!rd32(0x12409260));
    wr32(0x12409260, 1);
    wr32(0x12409264, sentinel);
    wr32(0x12409254, profiling_callback);
    uint32_t args[] = {0x1234, 0x5678};
    uint32_t priority[] = {0xfffffffe, 2};
    CHECK(kernel("SetThreadPriority", 2, priority));
    kernel("SetLastError", 1, &sentinel);
    c->ecx = object;
    invoke(0x121a4260, 2, args);
    CHECK(consumed == 1);
    c->ecx = object;
    invoke(0x121a4300, 2, args);
    CHECK(consumed == 2);
    CHECK(kernel("GetLastError", 0, NULL) == sentinel);
    priority[1] = 0;
    CHECK(kernel("SetThreadPriority", 2, priority));
}

static void check_unwind(uint32_t entry) {
    CPU *c = rt_cur();
    CHECK(rd32(c->fs_base) == UINT32_MAX);
    uint32_t args[] = {0, 0, 0, sentinel};
    CHECK(invoke(entry, 4, args) == sentinel);
    CHECK(rd32(c->fs_base) == UINT32_MAX);
}

static void load_fixture(Module *fixture, const char *directory) {
    char image[PATH_MAX];
    CHECK(snprintf(image, sizeof image, "%s/fixture.XXXXXX", directory) < (int)sizeof image);
    int fd = mkstemp(image);
    CHECK(fd >= 0 && !ftruncate(fd, fixture->size) && !close(fd));
    CHECK(rt_try_load_module(fixture, image) && !unlink(image));
    hle_register_module(fixture,fixture->name);
}

int main(int argc, char **argv) {
    CHECK(argc == 3);
    Launch launch = {.game=argv[2], .docs=argv[2], .images=argv[1], .audit=true};
    startup_events_fd(fileno(stdout));
    CHECK(prepare_guest(&launch) == 0);

    uint32_t name = hle_wstr("nTdLl.DlL");
    uint32_t module = kernel("GetModuleHandleW", 1, &name);
    uint32_t ansi = gstrdup("NTDLL.DLL");
    kernel("SetLastError", 1, &sentinel);
    CHECK(kernel("LoadLibraryA", 1, &ansi));
    CHECK(module && kernel("LoadLibraryA", 1, &ansi) == module);
    CHECK(kernel("LoadLibraryW", 1, &name) == module);
    CHECK(kernel("GetModuleHandleA", 1, &ansi) == module);
    uint32_t full = hle_wstr("c:\\WINDOWS\\SYSTEM32\\ntdll.dll");
    CHECK(kernel("LoadLibraryW", 1, &full) == module);
    CHECK(kernel("GetModuleHandleW", 1, &full) == module);
    CHECK(kernel("GetLastError", 0, NULL) == sentinel);
    CHECK(rt_module_at(module) == rt_module_by_name("ntdll.dll"));
    CHECK(rt_module_at(module) && rt_module_at(module)->base == module);
    uint32_t path = ghalloc(260, 1);
    /* The VM carves a full 64 KiB allocation-granularity interval. */
    for (uint32_t offset=0; offset<0x10000; offset+=0x1000) {
        uint32_t mapping[] = {module+offset, path, 28};
        CHECK(kernel("VirtualQuery", 3, mapping) == 28);
        if (rd32(path+4) != module || rd32(path+16) != 0x1000 || rd32(path+24) != 0x1000000)
            fprintf(stderr,"Module VM +%x: base=%08x state=%08x type=%08x\n",
                    offset,rd32(path+4),rd32(path+16),rd32(path+24));
        CHECK(rd32(path+4) == module && rd32(path+16) == 0x1000 && rd32(path+24) == 0x1000000);
        CHECK(rt_module_at(module+offset) == rt_module_at(module));
        uint32_t release[] = {module+offset, 0, 0x8000};
        CHECK(!kernel("VirtualFree", 3, release));
    }
    CHECK(rt_module_at(module+0x10000) != rt_module_at(module));
    uint32_t path_args[] = {module, path, 260};
    CHECK(kernel("GetModuleFileNameA", 3, path_args));
    CHECK(!strcasecmp((const char *)M+path, "C:\\Windows\\System32\\ntdll.dll"));
    CHECK(!proc(module, "NtQueryInformationTHREAD", 0));
    CHECK(kernel("GetLastError", 0, NULL) == 127);
    CHECK(!proc(module, NULL, 1));
    CHECK(kernel("GetLastError", 0, NULL) == 127);
    kernel("SetLastError", 1, &sentinel);
    query_entry = proc(module, "NtQueryInformationThread", 0);
    CHECK(query_entry && kernel("GetLastError", 0, NULL) == sentinel);

    /* Map a small owned importer so ntdll's IAT is checked independently of
       whether a particular game build imports it statically. */
    static const FuncEntry funcs[] = {{worker_entry, guest_worker, 0},
                                     {profiling_callback, capture_profile, 0},
                                     {return_after_terminate_entry, return_after_terminate, 0},
                                     {explicit_exit_entry, explicit_exit, 0},
                                     {detach_dllmain_entry, detach_dllmain, 0},
                                     {normal_exit_entry, normal_exit, 0}};
    static const ImportEntry imports[] = {{0x35000000, "ntdll.dll", "RtlUnwind"},
                                          {0x35000004, "ntdll.dll", "NtQueryInformationThread"}};
    static const ExportEntry exports[] = {{0}};
    static Module fixture = {.name="ntdll-fixture.dll", .base=0x35000000, .size=4096,
                             .entry=detach_dllmain_entry,
                             .funcs=funcs, .nfuncs=sizeof funcs/sizeof *funcs,
                             .imports=imports, .nimports=2, .exports=exports};
    static const FuncEntry nested_funcs[] = {{nested_dllmain_entry, nested_dllmain, 0}};
    static const ExportEntry nested_exports[] = {{"FixtureExport", nested_dllmain_entry}, {0}};
    static Module nested_fixture = {.name="ntdll-nested-fixture.dll", .base=nested_dll_base, .size=4096,
                                    .entry=nested_dllmain_entry, .funcs=nested_funcs, .nfuncs=1,
                                    .exports=nested_exports};
    load_fixture(&fixture,argv[2]);
    CHECK(hle_dll_attach(&fixture));
    load_fixture(&nested_fixture,argv[2]);
    CHECK(proc(nested_dll_base, "FixtureExport", 0) == nested_dllmain_entry);
    uint32_t unwind = proc(module, "RtlUnwind", 0);
    CHECK(unwind == hle_resolve_impl("ntdll.dll", "RtlUnwind"));
    CHECK(rd32(fixture.base) == unwind && rd32(fixture.base+4) == query_entry);
    check_unwind(unwind);
    check_unwind(rd32(fixture.base));
    check_unwind(hle_resolve_impl("kernel32.dll", "RtlUnwind"));
    check_query(kernel("GetCurrentThreadId", 0, NULL));
    check_core(module);

    uint32_t handles[2], info = ghalloc(24, 1), finished = ghalloc(28, 1);
    for (unsigned i = 0; i < 2; ++i) {
        uint32_t args[] = {0, 0, worker_entry, info+8*i, 0, info+16+4*i};
        handles[i] = kernel("CreateThread", 6, args);
        CHECK(handles[i]);
    }
    for (unsigned i = 0; i < 2; ++i) {
        uint32_t args[] = {handles[i], 5000};
        CHECK(kernel("WaitForSingleObject", 2, args) == 0);
        CHECK(rd32(info+8*i) == rd32(info+16+4*i));
        CHECK(rd32(info+8*i+4) != rt_cur()->fs_base && rd32(info+8*i+4));
        uint32_t query[] = {handles[i], 0, finished, 28, 0};
        CHECK(invoke(query_entry, 5, query) == 0);
        CHECK(rd32(finished) == sentinel && rd32(finished+12) == rd32(info+8*i));
        CHECK(kernel("CloseHandle", 1, args));
        CHECK(invoke(query_entry, 5, query) == 0xc0000008);
    }
    CHECK(rd32(info) != rd32(info+8));
    check_terminate_before_return();
    check_terminate_during_detach(module,false);
    check_terminate_during_detach(module,true);
    CHECK(kernel("FreeLibrary", 1, &module));
    CHECK(kernel("FreeLibrary", 1, &module));
    CHECK(kernel("FreeLibrary", 1, &module));
    CHECK(kernel("FreeLibrary", 1, &module));
    CHECK(kernel("GetModuleHandleW", 1, &name) == module);
    CHECK(proc(module, "NtQueryInformationThread", 0) == query_entry);
    puts("ntdll guest query, static/dynamic unwind and both generated Core consumers passed");
    return 0;
}
