#define _GNU_SOURCE
#include "events.h"
#include "modules.h"
#include "physx_probe.h"
#include "native_window.h"
#include "audio.h"
#include "view.h"
#include "hle.h"
#include "compat_guest.h"
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <SDL.h>
#include <SDL_syswm.h>
#include <stdatomic.h>

static StartupModule modules[STARTUP_MODULES];
static uint32_t guest_result;
void me2_exclude_vmem_image(uint32_t base, uint32_t size);

static void configure_guest_command_line(void) {
    /* Use ME2's own AppCompat override, not fabricated platform capabilities.  ME2_GUEST_ARGS lets a
     * diagnostic run add engine switches (e.g. "-log") without changing the validated default line. */
    static char line[512];
    const char *extra = getenv("ME2_GUEST_ARGS");
    snprintf(line, sizeof line, "\"C:\\MassEffect2\\Binaries\\MassEffect2.exe\" -CompatScale=2%s%s",
             extra && *extra ? " " : "", extra && *extra ? extra : "");
    hle_set_cmdline(line);
}

#ifdef STARTUP_TEST
#include "../../tests/startup/compat_fixture.inc"
#include "../../tests/startup/console_fixture.inc"
#include "../../tests/startup/task3_host_fixture.inc"
#include "../../tests/startup/task3_fixture.inc"
#include "../../tests/startup/task3_recv_fixture.inc"
static int test_window_draw(bool window) {
    rt_init();
    uint32_t version=32, d3d=hle_call("d3d9.dll","Direct3DCreate9",1,&version);
    if (!d3d) return 2;
    uint32_t params=ghalloc(56,1), out=ghalloc(4,1);
    memset(M+params,0,56);
    wr32(params,800); wr32(params+4,600); wr32(params+8,22); wr32(params+12,1);
    wr32(params+24,1); wr32(params+28,0x10000); wr32(params+32,1);
    uint32_t create[]={d3d,0,1,0x10000,0x40,params,out};
    if (rt_call(&g_cpu,rd32(rd32(d3d)+16*4),7,create) || !rd32(out)) return 3;
    uint32_t dev=rd32(out), vt=rd32(dev);
    uint32_t clear[]={dev,0,0,1,0xff2070b0,0x3f800000,0}, present[]={dev,0,0,0,0};
    for (int i=0;i<8;i++) {
        if (rt_call(&g_cpu,rd32(vt+43*4),7,clear) || rt_call(&g_cpu,rd32(vt+17*4),5,present)) return 4;
        if (window) { if (me2_window_poll(40)) return 5; }
        else nanosleep(&(struct timespec){0,40000000},NULL);
    }
    return 0;
}
static int test_window_present(bool window) {
    startup_events_fd(fileno(stdout));
    if (window) {
        const char *why=me2_window_open();
        if (why) { startup_error(why); return 1; }
    }
    return test_window_draw(window);
}
typedef struct {
    SDL_Renderer *renderer;
    LoadingView *view;
    SDL_threadID owner;
    unsigned releases;
    bool expect_handoff;
    atomic_bool done;
    int result;
} WindowFixture;
static void release_fixture(void *p) {
    WindowFixture *f=p;
    if (SDL_ThreadID()!=f->owner) abort();
    f->releases++;
    if (f->view) { loading_view_close(f->view); return; }
    SDL_DestroyRenderer(f->renderer);
#if SDL_VERSION_ATLEAST(2, 28, 0)
    SDL_DestroyWindowSurface(me2_window_sdl());
#endif
}
static void *draw_fixture(void *p) {
    WindowFixture *f=p;
    f->result=test_window_draw(false);
    if (f->expect_handoff && !me2_window_acquire_for_present()) f->result=8;
    atomic_store(&f->done,true);
    return NULL;
}
static int test_window_handoff(const char *wpk, const char *wav, const char *font, bool expect_handoff) {
    startup_events_fd(fileno(stdout));
    const char *why=wpk ? me2_window_open_loading() : me2_window_open();
    if (why) { startup_error(why); return 1; }
    SDL_Window *w=me2_window_sdl();
    Uint32 id=SDL_GetWindowID(w);
    SDL_SysWMinfo before,after;
    SDL_VERSION(&before.version); SDL_VERSION(&after.version);
    if (!SDL_GetWindowWMInfo(w,&before) || (before.subsystem!=SDL_SYSWM_X11 && before.subsystem!=SDL_SYSWM_WAYLAND)) return 2;
    WindowFixture f={.owner=SDL_ThreadID(),.expect_handoff=expect_handoff};
    if (wpk) {
        f.view=loading_view_open(w,wpk,wav,font);
        if (!f.view) return 3;
        LoadingStatus status={.phase="проверка файлов"};
        for (int i=0;i<20;i++) {
            loading_view_tick(f.view,&status);
            if (me2_window_poll(5)) return 4;
        }
    } else {
        SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION,"0");
        f.renderer=SDL_CreateRenderer(w,-1,SDL_RENDERER_SOFTWARE);
        if (!f.renderer) return 3;
        SDL_SetRenderDrawColor(f.renderer,255,0,0,255);
        SDL_RenderClear(f.renderer); SDL_RenderPresent(f.renderer);
    }
    me2_window_arm_handoff(release_fixture,&f);
    startup_d3d9();
    if (me2_window_poll(5) || f.releases) return 4;
    pthread_t thread;
    if (pthread_create(&thread,NULL,draw_fixture,&f)) return 5;
    while (!atomic_load(&f.done)) if (me2_window_poll(10)) return 6;
    pthread_join(thread,NULL);
    if (f.result || f.releases!=(unsigned)expect_handoff || !SDL_GetWindowWMInfo(w,&after) || SDL_GetWindowID(w)!=id ||
        before.subsystem!=after.subsystem) return 7;
    if (before.subsystem==SDL_SYSWM_X11 && before.info.x11.window!=after.info.x11.window) return 8;
    if (before.subsystem==SDL_SYSWM_WAYLAND && before.info.wl.surface!=after.info.wl.surface) return 9;
    return 0;
}
static void unexpected_release(void *p) { (void)p; abort(); }
static void *acquire_fixture(void *p) { *(bool *)p=me2_window_acquire_for_present(); return NULL; }
static int test_window_cancel_handoff(void) {
    if (me2_window_open()) return 1;
    me2_window_arm_handoff(unexpected_release,NULL);
    pthread_t thread;
    bool acquired=true;
    if (pthread_create(&thread,NULL,acquire_fixture,&acquired)) return 2;
    while (!me2_window_test_request_pending()) SDL_Delay(1);
    SDL_Event e={.type=SDL_QUIT};
    if (SDL_PushEvent(&e)!=1 || !me2_window_poll(20)) return 3;
    pthread_join(thread,NULL);
    return acquired ? 4 : 0;
}
static bool test_input_event(SDL_Event event) {
    return SDL_PushEvent(&event)==1 && !me2_window_poll(0);
}
static bool test_input_pressed(uint32_t vk) {
    return (hle_call("user32.dll","GetAsyncKeyState",1,&vk) & 0x8000u)!=0;
}
static uint32_t test_input_device(uint32_t guid_word) {
    uint32_t storage=ghalloc(24,1);
    uint32_t init[]={0,0x800,0,storage,0};
    if (hle_call("dinput8.dll","DirectInput8Create",5,init)) return 0;
    uint32_t di=rd32(storage);
    if (!di) return 0;
    wr32(storage+8,guid_word);
    uint32_t create[]={di,storage+8,storage+4,0};
    if (rt_call(rt_cur(),rd32(rd32(di)+12),4,create)) return 0;
    return rd32(storage+4);
}
static bool test_input_device_state(uint32_t device, uint32_t size, uint32_t out) {
    uint32_t args[]={device,size,out};
    return rt_call(rt_cur(),rd32(rd32(device)+36),3,args)==0;
}
static void queue_input_during_release(void *p) {
    SDL_Event key={.key={.type=SDL_KEYDOWN,.windowID=SDL_GetWindowID(me2_window_sdl()),
                        .keysym={.scancode=SDL_SCANCODE_SPACE}}};
    *(bool *)p=SDL_PushEvent(&key)==1;
}
static int test_window_input(bool loading) {
    rt_init();
    if (loading ? me2_window_open_loading() : me2_window_open()) return 1;
    uint32_t keyboard=test_input_device(0x6f1d2b61), mouse=test_input_device(0x6f1d2b60);
    uint32_t state=ghalloc(256,1);
    if (!keyboard || !mouse) return 14;
    uint32_t id=SDL_GetWindowID(me2_window_sdl());
    SDL_Event focus={.window={.type=SDL_WINDOWEVENT,.windowID=id,.event=SDL_WINDOWEVENT_FOCUS_GAINED}};
    SDL_Event key={.key={.type=SDL_KEYDOWN,.windowID=id,.keysym={.scancode=SDL_SCANCODE_SPACE}}};
    if (loading) {
        bool queued=false;
        me2_window_arm_handoff(queue_input_during_release,&queued);
        if (!test_input_event(focus) || !test_input_event(key) || test_input_pressed(0x20)) return 2;
        pthread_t thread;
        bool acquired=false;
        if (pthread_create(&thread,NULL,acquire_fixture,&acquired)) return 3;
        while (!me2_window_test_request_pending()) SDL_Delay(1);
        if (me2_window_poll(0) || pthread_join(thread,NULL) || !acquired || !queued) return 4;
        if (!test_input_event(focus) || test_input_pressed(0x20)) {
            fputs("SDL Space queued during loading teardown reached the guest\n",stderr);
            return 18;
        }
    }
    if (!test_input_event(focus) || !test_input_event(key) || !test_input_pressed(0x20)) {
        fputs("SDL Space did not reach guest GetAsyncKeyState\n",stderr);
        return 5;
    }
    if (!test_input_device_state(keyboard,256,state) || rd8(state+0x39)!=0x80) return 15;
    SDL_Event button={.button={.type=SDL_MOUSEBUTTONDOWN,.windowID=id,.button=SDL_BUTTON_LEFT,.x=100,.y=100}};
    if (!test_input_event(button) || !test_input_pressed(1)) return 6;
    if (!test_input_device_state(mouse,16,state) || rd8(state+12)!=0x80) return 16;
    focus.window.event=SDL_WINDOWEVENT_FOCUS_LOST;
    if (!test_input_event(focus) || test_input_pressed(1) || test_input_pressed(0x20)) return 7;
    if (!test_input_device_state(keyboard,256,state) || rd8(state+0x39) ||
        !test_input_device_state(mouse,16,state) || rd8(state+12)) return 17;
    focus.window.event=SDL_WINDOWEVENT_FOCUS_GAINED;
    key.key.repeat=1;
    if (!test_input_event(focus) || !test_input_event(key) || test_input_pressed(0x20)) return 8;
    key.key.repeat=0;
    key.key.windowID=id+1;
    if (!test_input_event(key) || test_input_pressed(0x20)) return 9;
    key.key.windowID=id;
    key.key.keysym.scancode=SDL_SCANCODE_LSHIFT;
    if (!test_input_event(key) || !test_input_pressed(0x10) || !test_input_pressed(0xa0)) return 10;
    key.key.keysym.scancode=SDL_SCANCODE_RSHIFT;
    if (!test_input_event(key) || !test_input_pressed(0xa1)) return 11;
    key.key.type=SDL_KEYUP;
    key.key.keysym.scancode=SDL_SCANCODE_LSHIFT;
    if (!test_input_event(key) || !test_input_pressed(0x10) || test_input_pressed(0xa0)) return 12;
    key.key.keysym.scancode=SDL_SCANCODE_RSHIFT;
    if (!test_input_event(key) || test_input_pressed(0x10) || test_input_pressed(0xa1)) return 13;
    return 0;
}
static int test_window_resize_input(void) {
    if (me2_window_open() || test_window_draw(true)) return 1;
    SDL_Window *window=me2_window_sdl();
    uint32_t id=SDL_GetWindowID(window), position=ghalloc(8,1);
    SDL_Event focus={.window={.type=SDL_WINDOWEVENT,.windowID=id,.event=SDL_WINDOWEVENT_FOCUS_GAINED}};
    SDL_Event motion={.motion={.type=SDL_MOUSEMOTION,.windowID=id,.x=400,.y=300}};
    if (!test_input_event(focus) || !test_input_event(motion) ||
        !T3_U("GetCursorPos",position)) return 2;
    uint32_t x=rd32(position), y=rd32(position+4);
    SDL_SetWindowSize(window,1200,600);
    int w,h;
    SDL_GetWindowSize(window,&w,&h);
    if (w!=1200 || h!=600) return 3;
    SDL_Event resize={.window={.type=SDL_WINDOWEVENT,.windowID=id,.event=SDL_WINDOWEVENT_SIZE_CHANGED}};
    motion.motion.x=w/2;
    if (!test_input_event(resize) || !test_input_event(focus) || !test_input_event(motion) ||
        !T3_U("GetCursorPos",position)) return 4;
    if (x!=rd32(position) || y!=rd32(position+4)) {
        fprintf(stderr,"Cursor center moved on resize without another present: %u,%u -> %u,%u\n",
                x,y,rd32(position),rd32(position+4));
        return 5;
    }
    return 0;
}
static bool reject_relative_mouse;
int __real_SDL_SetRelativeMouseMode(SDL_bool enabled);
int __wrap_SDL_SetRelativeMouseMode(SDL_bool enabled) {
    return enabled && reject_relative_mouse ? SDL_SetError("test: relative mouse unsupported")
                                            : __real_SDL_SetRelativeMouseMode(enabled);
}
static int test_window_mouse_mode(void) {
    rt_init();
    if (me2_window_open()) return 1;
    uint32_t guest=T3_U("CreateWindowExW",0,hle_wstr("Fixture"),hle_wstr("Fixture"),0x10000000,
                        0,0,320,200,0,0,0,0);
    uint32_t id=SDL_GetWindowID(me2_window_sdl()), position=ghalloc(8,1);
    if (!guest) return 2;
    T3_U("ShowCursor",0);
    reject_relative_mouse=true;
    SDL_Event gained={.window={.type=SDL_WINDOWEVENT,.windowID=id,.event=SDL_WINDOWEVENT_FOCUS_GAINED}};
    if (!test_input_event(gained)) return 3;
    SDL_Event click={.button={.type=SDL_MOUSEBUTTONDOWN,.windowID=id,.button=SDL_BUTTON_LEFT,.x=400,.y=300}};
    if (!test_input_event(click) || !T3_U("GetCursorPos",position) || rd32(position)!=160 || rd32(position+4)!=100) {
        fputs("Rejected relative mode did not preserve absolute clicks\n",stderr);
        return 4;
    }
    SDL_Event lost=gained;
    lost.window.event=SDL_WINDOWEVENT_FOCUS_LOST;
    reject_relative_mouse=false;
    click.button.x=600;
    if (SDL_PushEvent(&lost)!=1 || SDL_PushEvent(&gained)!=1 || !test_input_event(click) ||
        !SDL_GetRelativeMouseMode() || !T3_U("GetCursorPos",position) || rd32(position)!=160) {
        fputs("Click after regaining focus used the old mouse mode\n",stderr);
        return 5;
    }
    return 0;
}
static unsigned attach_attempts;
static void rejected_attach(CPU *cpu) { ++attach_attempts; cpu->eax=0; cpu->esp+=16; }
static int test_failed_attach(const char *path) {
    static const FuncEntry funcs[]={{0x10000000,rejected_attach,0}};
    Module m={.name="test.dll",.base=0x10000000,.size=16,.entry=0x10000000,.funcs=funcs,.nfuncs=1};
    rt_init();
    if (!rt_try_load_module(&m,path)) return 1;
    hle_register_module(&m,"test.dll");
    if (hle_load_library("test.dll") || hle_load_library("test.dll")) return 2;
    return attach_attempts!=1;
}
static void fake_physx(CPU *cpu) { cpu->eax=rd32(cpu->esp+4); cpu->esp+=4; }
static int test_physx_probe(void) {
    static const FuncEntry funcs[]={{0x401000,fake_physx,0}};
    static const ExportEntry exports[]={{"NxCreatePhysicsSDK",0x401000},{0}};
    Module loader={.funcs=funcs,.nfuncs=1,.exports=exports};
    CPU cpu={.esp=0x200000};
    rt_init();
    if (!physx_probe_install(&loader)) return 1;
    wr32(cpu.esp+4,0);
    loader.funcs[0].fn(&cpu);
    if (cpu.eax || cpu.esp!=0x200004) return 2;
    cpu.esp=0x200000;
    wr32(cpu.esp+4,0x12345678);
    loader.funcs[0].fn(&cpu);
    return cpu.eax!=0x12345678 || cpu.esp!=0x200004;
}
static int test_vmem(void) {
    me2_exclude_vmem_image(0x00400000, 0x01029000);
    return hle_vmem_alloc(0x00800000, 0x1000, 0x3000)!=0 ||
           hle_vmem_alloc(0, 0x1000, 0x3000)!=0x01430000;
}
static int test_identity(void) {
    Module m={.name="MassEffect2.exe",.base=0x400000};
    const char *path="C:\\MassEffect2\\Binaries\\MassEffect2.exe";
    rt_init(); hle_register_module(&m,path);
    uint32_t arg=0;
    return strcmp(hle_module_path(0),path) ||
           rt_call(&g_cpu,hle_resolve("kernel32.dll","GetModuleHandleA"),1,&arg)!=m.base ||
           rt_call(&g_cpu,hle_resolve("kernel32.dll","GetModuleHandleW"),1,&arg)!=m.base;
}
static int argv_case(const char *input, const char *const *expected, unsigned n) {
    uint32_t count=ghalloc(4,1), wide=hle_wstr(input), args[]={wide,count};
    uint32_t result=hle_call("shell32.dll","CommandLineToArgvW",2,args);
    int ok=result && rd32(count)==n && !rd32(result+4*n);
    for (unsigned i=0;ok && i<n;i++) {
        char text[256];
        hle_wstr_utf8(rd32(result+4*i),text,sizeof(text));
        ok=!strcmp(text,expected[i]);
    }
    if (!ok) fprintf(stderr,"CommandLineToArgvW mismatch for: %s\n",input);
    if (result) ok &= !hle_call("kernel32.dll","LocalFree",1,&result);
    ghfree(count); ghfree(wide);
    return ok;
}
static int test_command_line(void) {
    rt_init();
    return !(argv_case("\"C:\\Игры ME2\\Game.exe\" -log \"a b\" \"\"",
                       (const char *[]) {"C:\\Игры ME2\\Game.exe","-log","a b",""},4) &&
             argv_case("\talpha beta",(const char *[]) {"","alpha","beta"},3) &&
             argv_case("app x\\\"y \"C:\\a\\\\\" z",(const char *[]) {"app","x\"y","C:\\a\\","z"},4) &&
             argv_case("",(const char *[]) {"C:\\MassEffect2\\Binaries\\MassEffect2.exe"},1));
}
static int test_power(void) {
    rt_init();
    uint32_t sys=ghalloc(36,1);
    hle_call("kernel32.dll","GetSystemInfo",1,&sys);
    uint32_t count=rd32(sys+20);
    if (!count || count>32) return 1;
    uint32_t size=count*24,out=ghalloc(size+4,0);
    memset(M+out,0xa5,size+4);
    uint32_t args[]={11,0,0,out,size-1};
    if (hle_call("powrprof.dll","CallNtPowerInformation",5,args)!=0xc0000023u || rd32(out)!=0xa5a5a5a5u) return 2;
    args[0]=99; args[4]=size;
    if (hle_call("powrprof.dll","CallNtPowerInformation",5,args)!=0xc00000bbu || rd32(out)!=0xa5a5a5a5u) return 3;
    args[0]=11;
    if (hle_call("powrprof.dll","CallNtPowerInformation",5,args)) return 4;
    for (uint32_t i=0;i<count;i++) {
        uint32_t p=out+i*24;
        if (rd32(p)!=i || rd32(p+4)==0xa5a5a5a5u || rd32(p+8)==0xa5a5a5a5u || rd32(p+16) || rd32(p+20)) return 5;
    }
    return rd32(out+size)!=0xa5a5a5a5u;
}
static int test_imm_without_host_ime(void) {
    rt_init();
    const char *dll="imm32.dll";
    if (!hle_resolve_impl(dll,"ImmGetContext") || !hle_resolve_impl(dll,"ImmCreateContext")) return 1;
    uint32_t args[]={0,hle_wstr("STATIC"),0,0x80000000u,24,36,640,360,0,0,0,0};
    uint32_t hwnd=hle_call("user32.dll","CreateWindowExW",12,args);
    if (!hwnd || hle_call(dll,"ImmGetContext",1,&hwnd)) return 2;
    uint32_t imc=hle_call(dll,"ImmCreateContext",0,NULL);
    if (!imc || hle_call(dll,"ImmGetContext",1,&hwnd)) return 3;
    return !hle_call(dll,"ImmDestroyContext",1,&imc);
}
static int test_wsa_events(void) {
    rt_init();
    const char *dll="ws2_32.dll", *wait="WSAWaitForMultipleEvents";
    uint32_t a=hle_call(dll,"WSACreateEvent",0,NULL), b=hle_call(dll,"WSACreateEvent",0,NULL);
    if (!a || !b || a==b) return 1;
    uint32_t list=ghalloc(8,0), args[]={2,list,0,0,0};
    wr32(list,a); wr32(list+4,b);
    if (hle_call(dll,wait,5,args)!=258) return 2;
    if (!hle_call(dll,"WSASetEvent",1,&b)) return 3;
    for (int i=0;i<2;i++) if (hle_call(dll,wait,5,args)!=1) return 4;
    args[2]=1;
    if (hle_call(dll,wait,5,args)!=258 || !hle_call(dll,"WSASetEvent",1,&a) || hle_call(dll,wait,5,args)!=0) return 5;
    if (!hle_call(dll,"WSAResetEvent",1,&a) || hle_call(dll,wait,5,args)!=258) return 6;
    if (!hle_call(dll,"WSACloseEvent",1,&a)) return 7;
    args[2]=0;
    if (hle_call(dll,wait,5,args)!=UINT32_MAX || hle_call("kernel32.dll","GetLastError",0,NULL)!=6) return 8;
    args[0]=0;
    if (hle_call(dll,wait,5,args)!=UINT32_MAX || hle_call("kernel32.dll","GetLastError",0,NULL)!=87) return 9;
    return !hle_call(dll,"WSACloseEvent",1,&b);
}
static int test_user32_monitor(uint32_t w, uint32_t h) {
    rt_init();
    const char *dll="user32.dll";
    uint32_t desktop=hle_call(dll,"GetDesktopWindow",0,NULL);
    uint32_t args[]={desktop,0};
    uint32_t monitor=hle_call(dll,"MonitorFromWindow",2,args);
    if (monitor!=0x00010001u) return 1;
    args[0]=0;
    if (hle_call(dll,"MonitorFromWindow",2,args)) return 2;
    args[1]=1;
    if (hle_call(dll,"MonitorFromWindow",2,args)!=monitor) return 3;
    uint32_t p=ghalloc(44,0);
    memset(M+p,0xa5,44);
    args[0]=monitor; args[1]=p;
    wr32(p,39);
    if (hle_call(dll,"GetMonitorInfoW",2,args) || rd32(p+4)!=0xa5a5a5a5u) return 4;
    wr32(p,40);
    if (!hle_call(dll,"GetMonitorInfoW",2,args)) return 5;
    return rd32(p)!=40 || rd32(p+4) || rd32(p+8) || rd32(p+12)!=w || rd32(p+16)!=h ||
        rd32(p+20) || rd32(p+24) || rd32(p+28)!=w || rd32(p+32)!=h ||
        rd32(p+36)!=1 || rd32(p+40)!=0xa5a5a5a5u;
}
static int test_user32_placement(void) {
    rt_init();
    const char *dll="user32.dll";
    uint32_t create[]={0,hle_wstr("STATIC"),0,0x80000000u,24,36,640,360,0,0,0,0};
    uint32_t hwnd=hle_call(dll,"CreateWindowExW",12,create);
    if (!hwnd) return 1;
    uint32_t p=ghalloc(48,0), rect=ghalloc(16,0), args[]={hwnd,p};
    memset(M+p,0xa5,48);
    wr32(p,44);
    if (!hle_call(dll,"GetWindowPlacement",2,args)) return 2;
    if (rd32(p)!=44 || rd32(p+4) || rd32(p+8)!=1 || rd32(p+28)!=24 || rd32(p+32)!=36 ||
        rd32(p+36)!=664 || rd32(p+40)!=396 || rd32(p+44)!=0xa5a5a5a5u) return 3;
    wr32(p+28,44); wr32(p+32,66); wr32(p+36,844); wr32(p+40,666);
    if (!hle_call(dll,"SetWindowPlacement",2,args)) return 4;
    if (!hle_call(dll,"IsWindowVisible",1,&hwnd)) return 5;
    wr32(p+36,43); /* inverted rectangle must not move or resize the window */
    if (hle_call(dll,"SetWindowPlacement",2,args)) return 6;
    if (!hle_call(dll,"GetWindowPlacement",2,args) || rd32(p+36)!=844) return 7;
    uint32_t rect_args[]={hwnd,rect};
    if (!hle_call(dll,"GetWindowRect",2,rect_args) || rd32(rect)!=44 || rd32(rect+4)!=66 ||
        rd32(rect+8)!=844 || rd32(rect+12)!=666) return 8;
    wr32(p,43);
    return hle_call(dll,"GetWindowPlacement",2,args)!=0 || rd32(p+44)!=0xa5a5a5a5u;
}
static int test_user32_hook(void) {
    rt_init();
    const char *dll="user32.dll";
    uint32_t args[]={13,0x963790u,0x400000u,0};
    uint32_t one=hle_call(dll,"SetWindowsHookExW",4,args);
    uint32_t two=hle_call(dll,"SetWindowsHookExW",4,args);
    if (!one || !two || one==two) return 1;
    args[0]=12;
    if (hle_call(dll,"SetWindowsHookExW",4,args)) return 2;
    args[0]=one; args[1]=0; args[2]=0x100u; args[3]=0xdeadbeefu;
    if (hle_call(dll,"CallNextHookEx",4,args)) return 3;
    if (!hle_call(dll,"UnhookWindowsHookEx",1,&one) || hle_call(dll,"UnhookWindowsHookEx",1,&one)) return 4;
    return !hle_call(dll,"UnhookWindowsHookEx",1,&two);
}
static int test_d3dx_version(void) {
    rt_init();
    uint32_t args[]={32,39};
    const char *dll="d3dx9_39.dll", *symbol="D3DXCheckVersion";
    if (hle_call(dll,symbol,2,args)!=1) return 1;
    args[1]=31;
    if (hle_call(dll,symbol,2,args)!=0) return 2;
    args[0]=31; args[1]=39;
    return hle_call(dll,symbol,2,args)!=0;
}
static float test_guest_float(uint32_t addr) {
    float value;
    memcpy(&value,M+addr,sizeof value);
    return value;
}
static int test_d3dx_inverse(void) {
    rt_init();
    const uint32_t mat=0x200000, out=mat+64, det=out+64;
    const float input[]={2,0,0,0, 0,4,0,0, 0,0,8,0, 6,8,16,1};
    const float expected[]={.5,0,0,0, 0,.25,0,0, 0,0,.125,0, -3,-2,-2,1};
    const char *dll="d3dx10_39.dll", *symbol="D3DXMatrixInverse";
    memcpy(M+mat,input,sizeof input);
    uint32_t args[]={out,det,mat};
    if (hle_call(dll,symbol,3,args)!=out || test_guest_float(det)!=64) return 1;
    for (unsigned i=0;i<16;i++) if (test_guest_float(out+4*i)!=expected[i]) return 2;
    args[0]=mat; args[1]=0;
    if (hle_call(dll,symbol,3,args)!=mat) return 3;
    for (unsigned i=0;i<16;i++) if (test_guest_float(mat+4*i)!=expected[i]) return 4;
    memset(M+mat,0,sizeof input);
    args[0]=out; args[1]=det;
    if (hle_call(dll,symbol,3,args) || test_guest_float(det)!=0) return 5;
    for (unsigned i=0;i<16;i++) if (test_guest_float(out+4*i)!=expected[i]) return 6;
    return 0;
}
static int test_resource(const char *path) {
    Module m={.name="MassEffect2.exe",.base=0x400000,.size=0x1000,.entry=0x400000};
    rt_init();
    if (!rt_try_load_module(&m,path)) return 1;
    hle_register_module(&m,"C:\\MassEffect2\\Binaries\\MassEffect2.exe");
    uint32_t find[]={0,1010,10};
    uint32_t handle=hle_call("kernel32.dll","FindResourceW",3,find);
    if (!handle) return 2;
    uint32_t args[]={0,handle};
    uint32_t loaded=hle_call("kernel32.dll","LoadResource",2,args);
    uint32_t size=hle_call("kernel32.dll","SizeofResource",2,args);
    uint32_t data=hle_call("kernel32.dll","LockResource",1,&loaded);
    if (!loaded || size!=1 || !data || rd8(data)!=0x5a) return 3;
    find[1]=1011;
    if (hle_call("kernel32.dll","FindResourceW",3,find) || rd32(g_cpu.fs_base+0x34)!=1814) return 4;
    find[1]=1010;
    wr32(m.base+0x248,0x1000);  /* corrupt payload RVA */
    if (hle_call("kernel32.dll","FindResourceW",3,find) ||
        hle_call("kernel32.dll","LoadResource",2,args) ||
        hle_call("kernel32.dll","LockResource",1,&loaded)) return 5;
    return 0;
}
#endif

static int failure(const char *module, const char *why) {
    char line[400];
    snprintf(line,sizeof(line),"%s: %s",module,why);
    startup_error(line);
    return 1;
}

static int images_check(const char *root, char paths[STARTUP_MODULES][PATH_MAX]) {
    /* Memory owned by the reference runtime, not by its VirtualAlloc free list. */
    static const struct { uint32_t low,high; const char *error; } reserved[]={
        {0x00100000,0x00400000,"guest image overlaps the main stack"},
        {0x20000000,0x30000000,"guest image overlaps the HLE heap"},
        {0x7ffde000,0x7ffe0000,"guest image overlaps the TEB or PEB"},
        {THUNK_BASE,THUNK_END,"guest image overlaps the HLE thunk range"},
    };
    for (unsigned i=0;i<STARTUP_MODULES;i++) {
        const Module *m=&modules[i].module;
        uint64_t end=(uint64_t)m->base+m->size;
        if (!m->base || !m->size || m->size>64u*1024*1024 || end>UINT64_C(0x100000000) ||
            m->entry<m->base || m->entry>=end) return failure(m->name,"invalid guest image interval or entry");
        for (unsigned j=0;j<sizeof(reserved)/sizeof(reserved[0]);j++)
            if (m->base<reserved[j].high && reserved[j].low<end) return failure(m->name,reserved[j].error);
        for (unsigned j=0;j<i;j++) {
            const Module *other=&modules[j].module;
            if (m->base<(uint64_t)other->base+other->size && other->base<end)
                return failure(m->name,"guest module intervals overlap");
        }
    }
    startup_progress("FILES",0,STARTUP_MODULES);
    for (unsigned i=0;i<STARTUP_MODULES;i++) {
        StartupModule *m=&modules[i];
        int n=snprintf(paths[i],PATH_MAX,"%s/%s/image.bin",root,m->directory);
        if (n<0 || n>=PATH_MAX) return failure(m->module.name,"image path too long");
        FILE *f=fopen(paths[i],"rb");
        if (!f) return failure(paths[i],strerror(errno));
        uint8_t *data=malloc(m->module.size);
        if (!data) { fclose(f); return failure(m->module.name,"image buffer allocation failed"); }
        bool complete=fread(data,1,m->module.size,f)==m->module.size && fgetc(f)==EOF && !ferror(f);
        bool crc=complete && rt_crc32(data,m->module.size)==m->crc;
        free(data); fclose(f);
        if (!complete) return failure(m->module.name,"incorrect image size or read error");
        if (!crc) return failure(m->module.name,"image CRC mismatch");
        startup_progress("FILES",i+1,STARTUP_MODULES);
    }
    return 0;
}

static void *guest_main(void *ignored) {
    (void)ignored;
    startup_entry();
    guest_result=rt_call(&g_cpu,modules[STARTUP_EXE].module.entry,0,NULL);
    return NULL;
}

typedef struct { const char *game, *docs, *images; bool verify, audit; } Launch;

static int load_guest_modules(char paths[STARTUP_MODULES][PATH_MAX], unsigned *loaded) {
    for (unsigned i=0;i<STARTUP_MODULES;i++) {
        StartupModule *m=&modules[i];
        rt_expect_image_crc(m->crc);
        if (!rt_try_load_module(&m->module,paths[i])) return failure(m->module.name,"runtime could not load image");
        hle_register_module(&m->module,m->winpath);
        ++*loaded;
    }
    return 0;
}

#ifdef STARTUP_TEST
static void unexpected_audit_attach(CPU *cpu) {
    (void)cpu;
    fputs("audit invoked DllMain\n",stderr);
    exit(1);
}

static void configure_audit_fixture(void) {
    /* Match modules.c's synthetic image bases; each IAT slot fits in 16 bytes. */
    static const FuncEntry attach[]={{0x400000,unexpected_audit_attach,0}};
    static const ImportEntry crt[]={{0x400004,"Fixture.dll","MiXeD"}};
    static const ImportEntry cpp[]={
        {0x401004,"FIXTURE.DLL","MiXeD"}, {0x401008,"kernel32.dll","GetCommandLineW"},
    };
    static const ImportEntry umbra[]={{0x408004,"Transitive.dll","#77"}};
    modules[STARTUP_CRT].module.funcs=attach;
    modules[STARTUP_CRT].module.nfuncs=1;
    modules[STARTUP_CRT].module.imports=crt;
    modules[STARTUP_CRT].module.nimports=sizeof(crt)/sizeof(crt[0]);
    modules[STARTUP_CPP].module.imports=cpp;
    modules[STARTUP_CPP].module.nimports=sizeof(cpp)/sizeof(cpp[0]);
    modules[STARTUP_UMBRA].module.imports=umbra;
    modules[STARTUP_UMBRA].module.nimports=sizeof(umbra)/sizeof(umbra[0]);
}
#endif

static int prepare_guest(const Launch *launch) {
    startup_modules(modules);
#ifdef STARTUP_TEST
    if (launch->audit) configure_audit_fixture();
#endif
    char paths[STARTUP_MODULES][PATH_MAX];
    if (images_check(launch->images,paths)) return 1;
    if (launch->verify) return 0;
    if (launch->audit) {
        if (setenv("ME1_LIST_MISSING","1",1)) return failure("import audit",strerror(errno));
    } else if (!physx_probe_install(&modules[STARTUP_PHYSX_LOADER].module)) {
        return failure("PhysXLoader.dll","SDK creation export has no corresponding generated code");
    }
    rt_init();
    me2_audio_install();
    for (unsigned i=0;i<STARTUP_MODULES;i++)
        me2_exclude_vmem_image(modules[i].module.base,modules[i].module.size);
    if (!me2_register_system_modules()) return failure("system DLLs","HLE registration failed");
    hle_fs_init(launch->game,launch->docs,NULL);
    configure_guest_command_line();
    static const unsigned eager[]={STARTUP_CRT,STARTUP_CPP,STARTUP_PHYSX_CUDART,
        STARTUP_GAME_COOKING,STARTUP_GAME_PHYSX_EXTENSIONS,STARTUP_UMBRA,
#if defined(STARTUP_MEDIA_COMPAT) && !defined(STARTUP_TEST)
        STARTUP_NVTT_CUDART,STARTUP_NVTT,STARTUP_BINK,
#endif
    };
    const unsigned nattach=sizeof(eager)/sizeof(eager[0]);
    if (!launch->audit) startup_progress("LIBS",0,nattach);
#ifdef STARTUP_TEST
    const char *fail_final_load=getenv("ME2_TEST_AUDIT_FAIL_FINAL_LOAD");
    /* Pass preflight, then make the actual loader reject the last image. */
    if (launch->audit && fail_final_load && !strcmp(fail_final_load,"1"))
        modules[STARTUP_MODULES-1].crc^=1u;
#endif
    unsigned loaded=0;
    if (load_guest_modules(paths,&loaded)) return 1;
    if (launch->audit) {
        /* Missing-import diagnostics are the audit payload, not optional logging. */
        if (fflush(stderr)==EOF || ferror(stderr))
            return failure("import audit","could not write import diagnostics");
        return startup_import_audit(loaded) ? 0 : failure("import audit","could not write IMPORT_AUDIT");
    }
    for (unsigned i=0;i<nattach;i++) {
        Module *m=&modules[eager[i]].module;
        if (!hle_dll_attach(m)) return failure(m->name,"DllMain attach failed");
        startup_progress("LIBS",i+1,nattach);
    }
    return 0;
}

typedef struct {
    Launch launch;
    LoadingView *view; /* SDL thread only */
    pthread_mutex_t lock;
    LoadingStatus status;
    char error[512];
    bool presented;
    int result;
} Combined;

static void loading_event(const char *line, void *p) {
    Combined *c=p;
    pthread_mutex_lock(&c->lock);
    if (!strncmp(line,"M2\tERROR\t",9)) {
        if (!c->error[0]) snprintf(c->error,sizeof(c->error),"%.*s",(int)strcspn(line+9,"\n"),line+9);
        c->status.phase="ошибка запуска";
    } else if (!c->error[0]) {
        if (!strcmp(line,"M2\tENTRY\n")) c->status.phase="выполняется код игры";
        else if (!strcmp(line,"M2\tD3D9\n")) c->status.phase="ожидание первого кадра";
        else if (!strcmp(line,"M2\tFIRST_PRESENT\n")) c->presented=true;
        else if (sscanf(line,"M2\tFILES\t%u\t%u",&c->status.files,&c->status.file_total)==2)
            c->status.phase="проверка файлов";
        else if (sscanf(line,"M2\tLIBS\t%u\t%u",&c->status.libraries,&c->status.library_total)==2)
            c->status.phase="загрузка библиотек";
    }
    pthread_mutex_unlock(&c->lock);
}

static void release_loading(void *p) {
    Combined *c=p;
    loading_view_close(c->view);
    c->view=NULL;
    fprintf(stderr,"[me2] loading handed off on SDL window %u\n",SDL_GetWindowID(me2_window_sdl()));
}

static void *combined_guest(void *p) {
    Combined *c=p;
    c->result=prepare_guest(&c->launch);
    if (!c->result) {
        guest_main(NULL);
        c->result=(int)(guest_result & 255u);
        fprintf(stderr,"[me2] guest entry returned %u\n",guest_result);
        pthread_mutex_lock(&c->lock);
        bool presented=c->presented;
        pthread_mutex_unlock(&c->lock);
        if (!presented) c->result=failure("guest","exited before the first window frame");
    }
    return NULL;
}

static int start_guest_thread(pthread_t *thread, void *(*run)(void *), void *context) {
    pthread_attr_t attr;
    int err=pthread_attr_init(&attr);
    if (err) return err;
    err=pthread_attr_setstacksize(&attr,256u<<20);
    if (!err) err=pthread_create(thread,&attr,run,context);
    pthread_attr_destroy(&attr);
    return err;
}

/* timeout/watchdog: `timeout` kills us with SIGTERM, so a run that stops making progress ends without any state. Dump
 * every guest thread (start routine, ESP, stack bounds and the return addresses on the stack) and the HLE counters so
 * the log says where each thread is blocked. Diagnostics only: the process still exits with the timeout status. */
static void on_terminate(int sig) {
    fprintf(stderr,"[me2] signal %d: guest thread state at termination\n",sig);
    hle_thread_stall_dump();
    hle_report();
    fflush(NULL);
    _Exit(124);
}

static int combined_window(Launch launch, const char *wpk, const char *wav, const char *font,
                           bool close_after_error) {
    const char *why=me2_window_open_loading();
    if (why) return failure("native window",why);
    Combined c={.launch=launch,.lock=PTHREAD_MUTEX_INITIALIZER,
                .status={.phase="проверка файлов",.shaders_unknown=true}};
    SDL_Window *w=me2_window_sdl();
    c.view=loading_view_open(w,wpk,wav,font);
    if (!c.view) return failure("loading window",SDL_GetError());
    loading_view_tick(c.view,&c.status);
    fprintf(stderr,"[me2] loading on SDL window %u\n",SDL_GetWindowID(w));
    me2_window_arm_handoff(release_loading,&c);
    startup_set_observer(loading_event,&c);
    pthread_t thread;
    int err=start_guest_thread(&thread,combined_guest,&c);
    bool joined=err!=0;
    if (err) c.result=failure("guest thread",strerror(err));
    for (;;) {
        if (me2_window_poll(c.view ? 12 : 25)) {
            loading_view_close(c.view);
            /* A D3D worker may own the native surface; let process exit tear it down. */
            _Exit(joined ? c.result : 0);
        }
        if (!joined) {
            err=pthread_tryjoin_np(thread,NULL);
            if (err!=0 && err!=EBUSY) _Exit(failure("guest thread join",strerror(err)));
            joined=err==0;
        }
        if (!c.view) { if (joined) _Exit(c.result); continue; }
        char error[sizeof(c.error)];
        pthread_mutex_lock(&c.lock);
        LoadingStatus status=c.status;
        memcpy(error,c.error,sizeof(error));
        pthread_mutex_unlock(&c.lock);
        status.failure=error[0] ? error : NULL;
        loading_view_tick(c.view,&status);
        if (close_after_error && joined && status.failure) {
            fprintf(stderr,"[me2] loading error displayed\n");
            SDL_Event e={.type=SDL_QUIT};
            if (SDL_PushEvent(&e)!=1) _Exit(c.result);
        }
    }
}

int main(int argc, char **argv) {
#ifdef STARTUP_TEST
    if (argc==4 && !strcmp(argv[1],"--test-winsock-wait-exit")) return test_winsock_wait_exit(argv[2],argv[3]);
    if (argc==2 && !strcmp(argv[1],"--test-winsock-tcp-recvfrom")) return test_winsock_tcp_recvfrom();
    if (argc==2 && !strcmp(argv[1],"--test-winsock-scatter")) return test_winsock_receives(0,NULL);
    if (argc==3 && !strcmp(argv[1],"--test-winsock-overlapped")) return test_winsock_receives(1,argv[2]);
    if (argc==3 && !strcmp(argv[1],"--test-winsock-loopback")) return test_winsock_loopback(argv[2]);
    if (argc==3 && !strcmp(argv[1],"--test-window-and-ime-compat"))
        return test_window_and_ime_compat(argv[2]);
    if (argc==3 && !strcmp(argv[1],"--test-console")) return test_console(argv[2]);
    if ((argc==3 || argc==4) && !strcmp(argv[1],"--test-compat"))
        return test_compat(argv[2],argc==4 ? argv[3] : NULL);
    if (argc==2 && !strcmp(argv[1],"--test-window-cancel-handoff")) return test_window_cancel_handoff();
    if (argc==2 && !strcmp(argv[1],"--test-window-input")) return test_window_input(false);
    if (argc==2 && !strcmp(argv[1],"--test-loading-window-input")) return test_window_input(true);
    if (argc==2 && !strcmp(argv[1],"--test-window-resize-input")) return test_window_resize_input();
    if (argc==2 && !strcmp(argv[1],"--test-window-mouse-mode")) return test_window_mouse_mode();
    if ((argc==2 || argc==5) && !strcmp(argv[1],"--test-window-handoff"))
        return argc==2 ? test_window_handoff(NULL,NULL,NULL,true) : test_window_handoff(argv[2],argv[3],argv[4],true);
    if (argc==2 && !strcmp(argv[1],"--test-window-no-handoff")) return test_window_handoff(NULL,NULL,NULL,false);
    if (argc==2 && !strcmp(argv[1],"--test-window-present")) return test_window_present(true);
    if (argc==2 && !strcmp(argv[1],"--test-window-headless")) return test_window_present(false);
    if (argc==2 && !strcmp(argv[1],"--test-first-present")) {
        startup_events_fd(fileno(stdout));
        startup_first_present();
        startup_first_present();
        return 0;
    }
    if (argc==2 && !strcmp(argv[1],"--test-startup-cmdline")) {
        rt_init();
        configure_guest_command_line();
        uint32_t line=hle_call("kernel32.dll","GetCommandLineW",0,NULL);
        if (!line) return 1;
        char text[256];
        hle_wstr_utf8(line,text,sizeof(text));
        puts(text);
        return 0;
    }
    if (argc==2 && !strcmp(argv[1],"--test-vmem")) return test_vmem();
    if (argc==2 && !strcmp(argv[1],"--test-wsa-events")) return test_wsa_events();
    if (argc==2 && !strcmp(argv[1],"--test-imm-no-host-ime")) return test_imm_without_host_ime();
    if (argc==4 && !strcmp(argv[1],"--test-user32-monitor"))
        return test_user32_monitor((uint32_t)strtoul(argv[2],NULL,10), (uint32_t)strtoul(argv[3],NULL,10));
    if (argc==2 && !strcmp(argv[1],"--test-user32-hook")) return test_user32_hook();
    if (argc==2 && !strcmp(argv[1],"--test-user32-placement")) return test_user32_placement();
    if (argc==2 && !strcmp(argv[1],"--test-physx-probe")) return test_physx_probe();
    if (argc==2 && !strcmp(argv[1],"--test-identity")) return test_identity();
    if (argc==2 && !strcmp(argv[1],"--test-command-line")) return test_command_line();
    if (argc==2 && !strcmp(argv[1],"--test-power")) return test_power();
    if (argc==2 && !strcmp(argv[1],"--test-d3dx-version")) return test_d3dx_version();
    if (argc==2 && !strcmp(argv[1],"--test-d3dx-inverse")) return test_d3dx_inverse();
    if (argc==3 && !strcmp(argv[1],"--test-resource")) return test_resource(argv[2]);
    if (argc==3 && !strcmp(argv[1],"--test-failed-attach")) return test_failed_attach(argv[2]);
#endif
    const char *game=NULL,*docs=NULL,*images=NULL,*wpk=NULL,*wav=NULL,*font=NULL;
    bool verify=false, audit=false, window=false, close_after_error=false;
    int fd=-1;
    for (int i=1;i<argc;i++) {
        if (!strcmp(argv[i],"--verify-only")) { verify=true; continue; }
        if (!strcmp(argv[i],"--audit-imports")) { audit=true; continue; }
        if (!strcmp(argv[i],"--window")) { window=true; continue; }
#ifdef STARTUP_TEST
        if (!strcmp(argv[i],"--test-close-after-error")) { close_after_error=true; continue; }
#endif
        if (i+1==argc) goto usage;
        if (!strcmp(argv[i],"--game")) game=argv[++i];
        else if (!strcmp(argv[i],"--images")) images=argv[++i];
        else if (!strcmp(argv[i],"--docs")) docs=argv[++i];
        else if (!strcmp(argv[i],"--loading-wpk")) wpk=argv[++i];
        else if (!strcmp(argv[i],"--loading-wav")) wav=argv[++i];
        else if (!strcmp(argv[i],"--loading-font")) font=argv[++i];
        else if (!strcmp(argv[i],"--events-fd")) {
            char *end;
            const char *arg=argv[++i];
            errno=0;
            long n=strtol(arg,&end,10);
            if (errno || arg==end || *end || n<3 || n>INT_MAX) goto usage;
            fd=(int)n;
        } else goto usage;
    }
    bool loading=wpk || wav || font;
    if (audit && (verify || window || loading || close_after_error)) goto usage;
    if (!game || !images || !docs || (loading ? (!window || verify || !wpk || !wav || !font) : fd<0)) goto usage;
    signal(SIGPIPE,SIG_IGN);
    signal(SIGTERM,on_terminate);
    signal(SIGINT,on_terminate);
    startup_events_fd(fd);
    Launch launch={game,docs,images,verify,audit};
    if (loading) return combined_window(launch,wpk,wav,font,close_after_error);
    int result=prepare_guest(&launch);
    if (result || verify || audit) return result;
    if (window) {
        const char *why=me2_window_open();
        if (why) return failure("native window",why);
    }
    pthread_t thread;
    int err=start_guest_thread(&thread,guest_main,NULL);
    if (err) return failure("guest thread",strerror(err));
    if (!window) pthread_join(thread,NULL);
    else {
        while ((err=pthread_tryjoin_np(thread,NULL))==EBUSY) {
            /* The renderer can still own the drawable; leave teardown to process exit. */
            if (me2_window_poll(25)) _Exit(0);
        }
        if (err) return failure("guest thread join",strerror(err));
    }
    fprintf(stderr,"[me2] guest entry returned %u\n",guest_result);
    return (int)(guest_result & 255u);
usage:
    fprintf(stderr,"usage: %s --game GAME --images GENERATED --docs STATE --events-fd FD [--verify-only] [--window]\n"
                   "       %s --audit-imports --game GAME --images GENERATED --docs STATE --events-fd FD\n"
                   "       %s --game GAME --images GENERATED --docs STATE --window --loading-wpk PACK --loading-wav WAV --loading-font FONT [--events-fd FD]\n",argv[0],argv[0],argv[0]);
    return 2;
}
