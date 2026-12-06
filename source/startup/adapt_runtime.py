"""Generate ME2-specific donor sources in the build directory."""
from pathlib import Path
import sys

source, target = map(Path, sys.argv[1:])
text = source.read_text()


def replace(old, new, count=1):
    global text
    if text.count(old) != count:
        raise SystemExit(f'{source.name}: donor anchor changed: {old!r}')
    text = text.replace(old, new)


def compat(anchor, section):
    replace(anchor, f'#define ME2_KERNEL_{section}\n#include "kernel_compat.inc"\n'
                    f'#undef ME2_KERNEL_{section}\n' + anchor)


# Shared implementations for ANSI names and both Winsock ordinal tables.
winsock = ((1,'accept',3), (2,'bind',3), (3,'closesocket',1), (4,'connect',3),
           (5,'getpeername',3), (6,'getsockname',3), (7,'getsockopt',5), (8,'htonl',1,'hton32'),
           (9,'htons',1,'hton16'), (10,'inet_addr',1), (11,'inet_ntoa',1), (12,'ioctlsocket',3),
           (13,'listen',2), (14,'ntohl',1,'hton32'), (15,'ntohs',1,'hton16'), (16,'recv',4),
           (17,'recvfrom',6), (18,'select',5), (19,'send',4), (20,'sendto',6), (21,'setsockopt',5),
           (22,'shutdown',2), (23,'socket',3), (51,'gethostbyaddr',3), (52,'gethostbyname',1),
           (57,'gethostname',2), (111,'WSAGetLastError',0), (112,'WSASetLastError',1),
           (115,'WSAStartup',2), (116,'WSACleanup',0))


if source.name == 'hle_vmem.c':
    anchor = 'static void host_release('
    replace(anchor, '''/* Permanent image ranges are excluded, not guest-releaseable reservations. */
void me2_exclude_vmem_image(uint32_t base, uint32_t size) {
    uint64_t lo = base & ~(GRAN - 1u), hi = ((uint64_t)base + size + GRAN - 1) & ~(uint64_t)(GRAN - 1u);
    pthread_mutex_lock(&g_vm_mx); vm_init();
    for (int i = 0; i < g_nfree; ) {
        Rng r = g_free[i];
        if (r.hi <= lo || r.lo >= hi) { ++i; continue; }
        if (lo > r.lo && hi < r.hi) {
            if (g_nfree >= (int)(sizeof g_free / sizeof g_free[0])) abort();
            memmove(g_free+i+2, g_free+i+1, (g_nfree-i-1)*sizeof(Rng));
            g_free[i].hi = (uint32_t)lo;
            g_free[i+1] = (Rng){ (uint32_t)hi, r.hi }; ++g_nfree; break;
        }
        if (lo > r.lo) { g_free[i++].hi = (uint32_t)lo; continue; }
        if (hi < r.hi) { g_free[i].lo = (uint32_t)hi; break; }
        memmove(g_free+i, g_free+i+1, (g_nfree-i-1)*sizeof(Rng)); --g_nfree;
    }
    pthread_mutex_unlock(&g_vm_mx);
}
''' + anchor)
    replace('typedef struct { uint32_t base, size; } Res;',
            'typedef struct { uint32_t base, size, protect; } Res;')
    start = text.index('uint32_t hle_vmem_alloc(')
    end = text.index('int hle_vmem_query(', start)
    replace(text[start:end], '#define ME2_KERNEL_VMEM\n#include "kernel_compat.inc"\n#undef ME2_KERNEL_VMEM\n')
elif source.name == 'hle_win32.c':
    start = '    { "ws2_32.dll", "#115"'
    end = '    { "wsock32.dll", "#51", 3, k_Ret0 },\n'
    replace(text[text.index(start):text.index(end) + len(end)], '')
    replace('RET(0x10900000u)', 'RET(hle_module_handle("MassEffect2.exe"))', 2)
    replace(r'val = "C:\\MassEffect\\Binaries\\";', r'val = "C:\\MassEffect2\\Binaries";')
    start = text.index('static void k_VirtualAlloc(')
    end = text.index('static void k_GetCurrentThreadId(', start)
    replace(text[start:end], '''extern void me2_VirtualAlloc(CPU *);
extern void me2_VirtualFree(CPU *);
extern void me2_VirtualProtect(CPU *);
''')
    replace('K("VirtualAlloc", 4, k_VirtualAlloc)', 'K("VirtualAlloc", 4, me2_VirtualAlloc)')
    replace('K("VirtualFree", 3, k_VirtualFree)', 'K("VirtualFree", 3, me2_VirtualFree)')
    replace('static void k_GetFileType(CPU* c) { uint32_t h = ARG(0); RET(h >= 0x10A && h <= 0x10C ? 2 : 1); }',
            'extern uint32_t me2_file_type(uint32_t);\n'
            'static void k_GetFileType(CPU* c) { uint32_t t=me2_file_type(ARG(0)); if (!t) hle_set_last_error(c,6); RET(t); }')
    replace('struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);',
            'extern void me2_guest_realtime(struct timespec *);\n    struct timespec ts; me2_guest_realtime(&ts);')
    replace('static pthread_mutex_t g_hle_mx;\n', '''static pthread_mutex_t g_hle_mx;
void me2_hle_lock(void) { pthread_mutex_lock(&g_hle_mx); rt_hle_depth++; }
void me2_hle_unlock(void) { rt_hle_depth--; pthread_mutex_unlock(&g_hle_mx); }
''')
    replace('else { pthread_mutex_lock(&g_hle_mx); rt_hle_depth++; d->fn(c); rt_hle_depth--; pthread_mutex_unlock(&g_hle_mx); }',
            'else { me2_hle_lock(); d->fn(c); me2_hle_unlock(); }')
    anchor = 'static const HleDef g_defs[] = {\n'
    compat(anchor, 'WIN32')
    replace('static void k_GetConsoleMode(CPU* c) { RET(0); }\n', '')
    replace('K("GetConsoleMode", 2, k_GetConsoleMode)', '')
    replace(anchor, '#include "console_compat.inc"\n' + anchor + ''.join(
        f'    {{ "kernel32.dll", "{name}", {n}, k_{name}, HLE_NOLOCK }},\n' for name,n in (
            ('GetConsoleMode',2), ('SetConsoleMode',2), ('GetNumberOfConsoleInputEvents',2),
            ('PeekConsoleInputA',4), ('ReadConsoleInputA',4), ('ReadConsoleInputW',4),
            ('ReadConsoleA',5), ('ReadConsoleW',5))))
    replace(anchor, anchor + ''.join(f'    {{ "kernel32.dll", "{name}", {n}, {fn} }},\n' for name,n,fn in (
        ('GetSystemDirectoryW',2,'k_GetSystemDirectoryW'), ('IsDBCSLeadByteEx',2,'k_IsDBCSLeadByteEx'),
        ('HeapCompact',2,'k_HeapCompact'), ('FatalAppExitA',2,'k_FatalAppExitA'), ('VirtualProtect',4,'me2_VirtualProtect'))))
elif source.name == 'hle_seh.c':
    start = text.index('static void k_VirtualQuery(')
    end = text.index('const HleDef hle_seh_defs[]', start)
    replace(text[start:end], 'extern void me2_VirtualQuery(CPU *);\n\n')
    replace('"VirtualQuery", 3, k_VirtualQuery', '"VirtualQuery", 3, me2_VirtualQuery')
    anchor = 'const HleDef hle_seh_defs[] = {\n'
    compat(anchor, 'SEH')
    replace(anchor, anchor + '    { "kernel32.dll", "DebugBreak", 0, k_DebugBreak, HLE_NOLOCK },\n')
elif source.name == 'hle_sys.c':
    replace(r'return "C:\\MassEffect\\Binaries\\MassEffect.exe";',
            r'return h ? "" : "C:\\MassEffect2\\Binaries\\MassEffect2.exe";')
    replace('if (g_reg[i].attached) { loader_unlock(); return 1; }',
            'if (g_reg[i].attached) { int ok = g_reg[i].attached > 0; loader_unlock(); return ok; }')
    replace('static pthread_mutex_t g_loader;', '''static pthread_mutex_t g_loader;
static _Thread_local unsigned loader_depth;
static _Thread_local uint32_t attaching;
_Static_assert(sizeof g_reg / sizeof *g_reg <= 32, "process attach mask capacity");''')
    replace('    pthread_mutex_lock(&g_loader);\n', '    pthread_mutex_lock(&g_loader);\n    ++loader_depth;\n')
    replace('static void loader_unlock(void) { pthread_mutex_unlock(&g_loader); }',
            '''static void loader_unlock(void) { --loader_depth; pthread_mutex_unlock(&g_loader); }

/* A guest thread can longjmp past nested loader calls. Finish any abandoned
 * process attach as failed before allowing another thread into the loader. */
void me2_loader_unwind(void) {
    if (attaching) {
        for (int i = 0; i < g_nreg; ++i)
            if (attaching & (UINT32_C(1) << i)) g_reg[i].attached = -1;
        attaching = 0;
    }
    while (loader_depth) loader_unlock();
}''')
    replace('uint32_t r = rt_call(rt_cur(), m->entry, 3, a);',
            '''uint32_t bit = UINT32_C(1) << i;
        attaching |= bit;
        uint32_t r = rt_call(rt_cur(), m->entry, 3, a);
        attaching &= ~bit;
        if (!r) g_reg[i].attached = -1;''')
    replace('!g_reg[i].attached', 'g_reg[i].attached <= 0', 2)
    replace('int attached, no_thread_calls;', 'int attached, no_thread_calls, system_hle;')
    anchor = 'uint32_t hle_module_handle(const char* name) {'
    replace(anchor, '#include "system_dlls.inc"\n' + anchor)
    replace('    for (int i = 0; i < g_nreg; i++) if (!strcasecmp(base_name(g_reg[i].path), base_name(name))) return g_reg[i].m->base;',
            '''    for (int i = 0; i < g_nreg; i++) {
        int match = g_reg[i].system_hle ? system_module_name_matches(name,g_reg[i].path)
                                        : !strcasecmp(base_name(g_reg[i].path),base_name(name));
        if (match) return g_reg[i].m->base;
    }''')
    replace('        uint32_t v = rt_find_export(g_reg[i].m, name);',
            '        uint32_t v = rt_find_export(g_reg[i].m, name);\n'
            '        if (!v && g_reg[i].system_hle) hle_set_last_error(rt_cur(),127); /* ERROR_PROC_NOT_FOUND */')
elif source.name == 'hle_fs.c':
    replace(r'"C:\\MassEffect"', r'"C:\\MassEffect2"')
    replace(r'\\BioWare\\Mass Effect\\Config', r'\\BioWare\\Mass Effect 2\\Config')
    replace(r'"C:\\MassEffect\\Binaries;', r'"C:\\MassEffect2\\Binaries;')
    replace('int used, fd, writable, islog,', 'int used, fd, writable, pipe_end, islog,')
    compat('static void k_ReadFile_(CPU* c);', 'FILE_IO')
    replace('static void k_ReadFile(CPU* c) { pthread_mutex_lock(&g_fio_mx); k_ReadFile_(c); pthread_mutex_unlock(&g_fio_mx); }',
            '''extern int me2_read_console_file(CPU *c);
static void k_ReadFile(CPU* c) {
    if (ARG(0)==0x10au && me2_read_console_file(c)) return;
    pthread_mutex_lock(&g_fio_mx);
    FHandle *f=fh_get(ARG(0));
    if (f && f->pipe_end) {
        int fd=f->pipe_end==1 ? me2_pipe_dup(f) : -1;
        uint32_t err=f->pipe_end!=1 ? 5 : fd<0 ? win_err(errno,1) : 0;
        pthread_mutex_unlock(&g_fio_mx);
        if (err) me2_win_fail(c,err); else me2_pipe_io(c,fd,0);
    } else { k_ReadFile_(c); pthread_mutex_unlock(&g_fio_mx); }
}''')
    replace('static void k_WriteFile(CPU* c) {', 'static void k_WriteFile_(CPU* c) {')
    replace('static void k_FlushFileBuffers(CPU* c) { FHandle* f = fh_get(ARG(0)); RET(f || ARG(0) == 0x10Bu || ARG(0) == 0x10Cu); if (!f) SETERR(E_INVALID_HANDLE); }\n', '')
    replace('K("WriteFile", 5, k_WriteFile)', 'KN("WriteFile", 5, k_WriteFile)')
    replace('static void k_GetLogicalDrives(CPU* c) { RET(1u << 2); }',
            'uint32_t me2_drive_mask(void) { return 1u << 2; }\n'
            'static void k_GetLogicalDrives(CPU* c) { RET(me2_drive_mask()); }')
    compat('static void k_GetSystemTime(CPU* c)', 'CLOCK')
    replace('struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); struct tm t; utc_tm(ts.tv_sec, &t);',
            'struct timespec ts; me2_guest_realtime(&ts); struct tm t; utc_tm(ts.tv_sec, &t);')
    anchor = 'const HleDef hle_fs_defs[] = {\n'
    compat(anchor, 'FILESYSTEM')
    replace(anchor, anchor + ''.join(f'    {{ "kernel32.dll", "{name}", {n}, k_{name} }},\n' for name,n in (
        ('CreatePipe',4), ('PeekNamedPipe',6), ('GetVolumeInformationW',8),
        ('SetLocalTime',1), ('GetTimeFormatA',6), ('GetDateFormatA',6))))
elif source.name == 'hle_thread.c':
    replace('#include "hle.h"', '#include "compat_guest.h"')
    replace('    int suspend, done, terminated, is_main;',
            '    int suspend, done, terminated, is_main;\n    int exit_published; /* protected by g_kmx, along with exit_code */\n    int32_t base_priority;')
    anchor = 'static uint32_t cur_tid(CPU* c)'
    replace(anchor, '''static int thread_terminated(const GThread *t) {
    return __atomic_load_n(&t->terminated, __ATOMIC_RELAXED);
}
/* g_kmx protects the terminal result. The wait handle signals at cleanup. */
static void publish_thread_exit_locked(GThread *t, uint32_t code) {
    if (t->exit_published) return;
    t->exit_code = code;
    t->exit_published = 1;
}
static uint32_t thread_exit_status_locked(const GThread *t) {
    return t->done || thread_terminated(t) ? t->exit_code : STILL_ACTIVE;
}
''' + anchor)
    replace('static void k_SetThreadPriority(CPU* c) { RET(1); }\n'
            'static void k_GetThreadPriority(CPU* c) { RET(0); }', '#include "ntdll_compat.inc"')
    wait_sig = '(CPU* c, uint32_t n, const uint32_t* hs, int all, uint32_t ms)'
    replace(f'uint32_t hle_wait{wait_sig} {{',
            f'static uint32_t wait_objects{wait_sig[:-1]}, int events_only) {{')
    anchor = '    pthread_mutex_lock(&g_kmx);\n    for (uint32_t i = 0; i < n; i++) {\n        uint32_t h = hs[i]'
    replace(anchor, '''    pthread_mutex_lock(&g_kmx);
    if (events_only) for (uint32_t i = 0; i < n; i++) {
        KObj* o = ko_get(hs[i]);
        if (!o || o->type != KO_EVENT) {
            pthread_mutex_unlock(&g_kmx);
            hle_set_last_error(c, ERROR_INVALID_HANDLE);
            return WAIT_FAILED;
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t h = hs[i]''')
    anchor = 'static void k_WaitForSingleObject(CPU* c)'
    replace(anchor, f'''uint32_t hle_wait{wait_sig} {{
    return wait_objects(c, n, hs, all, ms, 0);
}}
''' + anchor)
    anchor = 'static void thread_finish(GThread* t) {'
    replace(anchor, """extern unsigned me2_queue_thread_message(uint32_t, uint32_t, uint32_t, uint32_t);
extern void me2_drop_thread_messages(uint32_t);
unsigned me2_post_live_thread(uint32_t tid, uint32_t msg, uint32_t wp, uint32_t lp) {
    unsigned error = 1444; /* ERROR_INVALID_THREAD_ID */
    pthread_mutex_lock(&g_kmx);
    for (GThread* t = g_threads; tid && t; t = t->next) {
        if (t->tid != tid || t->done || thread_terminated(t)) continue;
        error = me2_queue_thread_message(tid, msg, wp, lp);
        break;
    }
    pthread_mutex_unlock(&g_kmx);
    return error;
}
""" + anchor)
    replace('    t->done = 1;\n', '    t->done = 1;\n    me2_drop_thread_messages(t->tid);\n')
    replace('static void* thread_main(void* p) {',
            'void me2_winsock_drop_thread(uint32_t tid);\nstatic void* thread_main(void* p) {')
    replace('    hle_hb_thread_exit();', '    me2_winsock_drop_thread(t->tid);\n    hle_hb_thread_exit();')
    replace('    /* main thread: Windows keeps the process alive while other threads run */',
            '    me2_winsock_drop_thread(t->tid);\n    /* main thread: Windows keeps the process alive while other threads run */')
    replace('!t->terminated', '!thread_terminated(t)', 4)
    replace('if (self->terminated)', 'if (thread_terminated(self))')
    replace('    if (term) exit_current_thread(self->exit_code);', '    if (term) hle_thread_check();')
    replace('            t->exit_code = rt_call(&t->cpu, t->start, 1, (uint32_t*)&t->param);',
            '''            uint32_t code = rt_call(&t->cpu, t->start, 1, (uint32_t*)&t->param);
            pthread_mutex_lock(&g_kmx);
            publish_thread_exit_locked(t, code);
            pthread_mutex_unlock(&g_kmx);''')
    replace('    if (!setjmp(t->exit_jb)) {',
            '    volatile int detaching = 0;\n    if (!setjmp(t->exit_jb)) {')
    replace('''    }
    t->cpu.esp = sp0; rt_eh_reset();
    if (!thread_terminated(t)) hle_dll_notify(&t->cpu, 3);                       /* DLL_THREAD_DETACH */''',
            '''    } else {
        /* ExitThread/TerminateThread may abandon a guest loader callback. */
        hle_unwind_locks(0);
        me2_loader_unwind();
        hle_hb_leave();
    }
    t->cpu.esp = sp0; rt_eh_reset();
    if (!detaching && !thread_terminated(t)) {
        detaching = 1;
        hle_dll_notify(&t->cpu, 3);                                     /* DLL_THREAD_DETACH */
    }''')
    replace('    if (g_thr_trace > 1) fprintf(stderr, "[hle] thread %u exit(%u)\\n", t->tid, t->exit_code);',
            '''    if (g_thr_trace > 1) {
        pthread_mutex_lock(&g_kmx);
        uint32_t code = t->exit_code;
        pthread_mutex_unlock(&g_kmx);
        fprintf(stderr, "[hle] thread %u exit(%u)\\n", t->tid, code);
    }''')
    replace('    t->exit_code = code;\n    if (!t->is_main) longjmp(t->exit_jb, 1);',
            '''    pthread_mutex_lock(&g_kmx);
    publish_thread_exit_locked(t, code);
    pthread_mutex_unlock(&g_kmx);
    if (!t->is_main) longjmp(t->exit_jb, 1);''')
    replace('    if (t && __atomic_load_n(&t->terminated, __ATOMIC_RELAXED) && !t->is_main) exit_current_thread(t->exit_code);',
            '    if (t && thread_terminated(t) && !t->is_main) longjmp(t->exit_jb, 1);')
    replace('static void k_TerminateThread(CPU* c) {',
            'static void rx_wake_terminated_waiters(void);\nstatic void k_TerminateThread(CPU* c) {\n    int wake_rx = 0;')
    replace('    if (t && !t->is_main && t != self_thread() && !t->done) {',
            '''    int valid = t != NULL, is_self = t == self_thread();
    if (valid && !t->is_main && !is_self && !t->done && !thread_terminated(t)) {''')
    replace('        t->exit_code = code; __atomic_store_n(&t->terminated, 1, __ATOMIC_RELAXED); t->suspend = 0; kwake();',
            '''        publish_thread_exit_locked(t, code);
        __atomic_store_n(&t->terminated, 1, __ATOMIC_RELEASE);
        t->suspend = 0;
        kwake();
        wake_rx = 1;''')
    replace('    pthread_mutex_unlock(&g_kmx);\n    if (!t) { hle_set_last_error(c, ERROR_INVALID_HANDLE); RET(0); return; }\n    if (t == self_thread())',
            '    pthread_mutex_unlock(&g_kmx);\n    if (wake_rx) rx_wake_terminated_waiters();\n    if (!valid) { hle_set_last_error(c, ERROR_INVALID_HANDLE); RET(0); return; }\n    if (is_self)')
    replace('t->done || t->terminated ? t->exit_code : STILL_ACTIVE', 'thread_exit_status_locked(t)')
    ws_defs = ''.join(f'    {{ "{dll}.dll", "{key}", {n}, ws_{(handler or [name])[0]}, HLE_NOLOCK }},\n'
                      for i, name, n, *handler in winsock for dll in ('ws2_32', 'wsock32') for key in (name, f'#{i}'))
    anchor = 'const HleDef hle_thread_defs[] = {\n'
    replace(anchor, '#include "winsock_events.inc"\n#include "winsock_compat.inc"\n#include "winsock_receive.inc"\n' + anchor + ws_defs +
            '    { "ntdll.dll", "NtQueryInformationThread", 5, nt_QueryInformationThread, HLE_NOLOCK },\n'
            '    { "ws2_32.dll", "WSARecv", 7, ws_WSARecv, HLE_NOLOCK },\n'
            '    { "ws2_32.dll", "WSARecvFrom", 9, ws_WSARecvFrom, HLE_NOLOCK },\n'
            '    { "ws2_32.dll", "WSAGetOverlappedResult", 5, ws_WSAGetOverlappedResult, HLE_NOLOCK },\n'
            '    { "ws2_32.dll", "WSAIoctl", 9, ws_WSAIoctl, HLE_NOLOCK },\n' +
            '    { "ws2_32.dll", "WSACreateEvent", 0, wsa_create_event, HLE_NOLOCK },\n'
            '    { "ws2_32.dll", "WSACloseEvent", 1, wsa_close_event, HLE_NOLOCK },\n'
            '    { "ws2_32.dll", "WSASetEvent", 1, k_SetEvent, HLE_NOLOCK },\n'
            '    { "ws2_32.dll", "WSAResetEvent", 1, k_ResetEvent, HLE_NOLOCK },\n'
            '    { "ws2_32.dll", "WSAWaitForMultipleEvents", 5, wsa_wait_events, HLE_NOLOCK },\n')
elif source.name == 'hle_exe.c':
    start = '    /* wsock32 ordinals'
    end = 'D("wsock32.dll", "#116", 0, r0)\n'
    replace(text[text.index(start):text.index(end) + len(end)], '')
    start = 'static void ws_WSAStartup('
    end = '/* ---------------- NxCooking.dll'
    replace(text[text.index(start):text.index(end)], '')
    replace('id, inst, tid; int32_t', 'id, inst, tid, imc, imc_borrows; int32_t')
    replace('time; int32_t x, y; uint32_t frame;', 'time; int32_t x, y; uint32_t frame, tid;')
    replace('    if (g_mq_head - g_mq_tail >= MQ) g_mq_tail++;', """    if (g_mq_head - g_mq_tail >= MQ) {
        /* Input may evict older input, but not a successfully posted thread message. */
        unsigned i = g_mq_tail;
        while (i != g_mq_head && !g_mq[i % MQ].hwnd) ++i;
        if (i == g_mq_head) return;
        while (i != g_mq_tail) {
            g_mq[i % MQ] = g_mq[(i - 1) % MQ];
            --i;
        }
        ++g_mq_tail;
    }""")
    replace('q->hwnd = hwnd; q->msg',
            'q->hwnd = hwnd; Win* owner = win_get(hwnd); q->tid = owner ? owner->tid : 0; q->msg')
    replace('    if (hwnd && hwnd != 0xFFFFFFFFu && q->hwnd != hwnd) return 0;',
            '    if (hwnd == UINT32_MAX ? q->hwnd != 0 : hwnd && q->hwnd != hwnd) return 0;')
    replace('        if (!msg_match(q, ARG(1), ARG(2), ARG(3))) continue;',
            '        if (q->tid != rd32(c->fs_base + 0x24) || !msg_match(q, ARG(1), ARG(2), ARG(3))) continue;')
    replace('    for (unsigned i = g_mq_tail; i != g_mq_head; i++) if (g_mq[i % MQ].msg == 0x0020) return;',
            '    for (unsigned i = g_mq_tail; i != g_mq_head; i++) if (g_mq[i % MQ].hwnd == hwnd && g_mq[i % MQ].msg == 0x0020) return;')
    replace('if (q->msg == 0x0201 || q->msg == 0x0204)', 'if (q->hwnd && (q->msg == 0x0201 || q->msg == 0x0204))', 2)
    replace('if (q->msg == 0x0202 || q->msg == 0x0205)', 'if (q->hwnd && (q->msg == 0x0202 || q->msg == 0x0205))')
    replace('            vk_sync(q->msg, q->wp);', '            if (q->hwnd) vk_sync(q->msg, q->wp);')
    replace('U("LoadCursorW", 2, u_LoadRes)', 'U("LoadCursorW", 2, u_LoadCursorW)')
    anchor = 'const HleDef hle_exe_defs[] = {\n'
    functions = ('FindResourceW', 'LoadResource', 'SizeofResource', 'LockResource')
    declarations = ''.join(f'extern void me2_{name}(CPU *c);\n' for name in (*functions, 'CallNtPowerInformation'))
    replace('static int ncpu(void) { long n = sysconf(_SC_NPROCESSORS_ONLN); return n < 1 ? 1 : n > 32 ? 32 : (int)n; }',
            'extern int me2_cpu_count(void);\nstatic int ncpu(void) { return me2_cpu_count(); }')
    replace(anchor, '#include "user32_compat.inc"\n#include "imm32_compat.inc"\nextern void me2_CommandLineToArgvW(CPU *c);\n' + declarations + anchor +
            '    { "shell32.dll", "CommandLineToArgvW", 2, me2_CommandLineToArgvW },\n'
            ''.join(f'    {{ "imm32.dll", "{name}", {n}, im_{name} }},\n' for name,n in (
                ('ImmCreateContext',0), ('ImmGetContext',1), ('ImmAssociateContext',2),
                ('ImmDestroyContext',1), ('ImmGetCompositionStringW',4), ('ImmReleaseContext',2))) +
            '    { "powrprof.dll", "CallNtPowerInformation", 5, me2_CallNtPowerInformation },\n')
    user32 = '#define U(n, a, f) D("user32.dll", n, a, f)\n'
    replace(user32, user32 +
            '    U("SetWindowTextA", 2, u_SetWindowTextA) U("GetWindowTextW", 3, u_GetWindowTextW)\n'
            '    U("LoadCursorA", 2, u_LoadCursorA) U("GetCursorInfo", 1, u_GetCursorInfo) U("PostThreadMessageW", 4, u_PostThreadMessageW)\n'
            '    U("MonitorFromWindow", 2, u_MonitorFromWindow) U("GetMonitorInfoW", 2, u_GetMonitorInfoW)\n'
            '    U("GetWindowPlacement", 2, u_GetWindowPlacement) U("SetWindowPlacement", 2, u_SetWindowPlacement)\n'
            '    U("SetWindowsHookExW", 4, u_SetWindowsHookExW) U("UnhookWindowsHookEx", 1, u_UnhookWindowsHookEx)\n'
            '    U("CallNextHookEx", 4, u_CallNextHookEx)\n')
    for name, nargs in zip(functions, (3, 2, 2, 1)):
        replace(f'D("kernel32.dll", "{name}", {nargs}, r0)',
                f'D("kernel32.dll", "{name}", {nargs}, me2_{name})')
    compat(anchor, 'SYSTEM')
    replace(anchor, '#include "system_compat.inc"\n' + anchor +
            '    { "kernel32.dll", "EnumSystemLocalesW", 2, k_EnumSystemLocalesW, HLE_NOLOCK },\n' +
            ''.join(f'    {{ "{dll}.dll", "{name}", {n}, k_{name} }},\n' for dll,name,n in (
                ('kernel32','GetProcessAffinityMask',3), ('kernel32','SetProcessAffinityMask',2),
                ('kernel32','GlobalMemoryStatusEx',1), ('kernel32','Beep',2),
                ('msvcrt','_getdrives',0), ('faultrep','ReportFault',2),
                ('wininet','InternetGetConnectedState',2), ('netapi32','Netbios',1))))
elif source.name == 'rt.c':
    anchor = 'Module* rt_module_at(uint32_t va) {'
    replace(anchor, '''/* Host-backed functions are dispatched through HLE thunks; this record
 * owns the guest address interval and is visible to the normal import loader. */
int me2_register_hle_image(Module *m) {
    if (g_nmods == MAX_MODULES || rt_module_by_name(m->name)) return 0;
    m->base = me2_reserve_module_range(&m->size);
    if (!m->base) return 0;
    g_mods[g_nmods++] = m;
    return 1;
}
''' + anchor)
    replace('e = m ? bsearch(', 'e = m && m->nfuncs ? bsearch(')
    anchor = 'void rt_init(void) {'
    replace(anchor, '''uint32_t me2_main_control_page(uint32_t address) {
    uint32_t page=address & ~0xfffu;
    return page==TEB_VA || page==PEB_VA ? page : 0;
}
''' + anchor)
    replace('    hle_init();', '    extern void me2_capture_system_affinity(void);\n'
            '    me2_capture_system_affinity();\n    hle_init();')
    anchor = 'void dispatch_call(CPU* c, uint32_t t) {'
    replace(anchor, '''int me2_guest_callback(uint32_t target) {
    const FuncEntry *f=lookup(target);
    return f && f->fn && !f->owner;
}
''' + anchor)
    anchor = 'void rt_fault(CPU* c, uint32_t eip, const char* why) {\n'
    replace(anchor, anchor + '    char fault[400];\n    snprintf(fault, sizeof fault, "Guest fault at %08x: %s", eip, why);\n    startup_error(fault);\n')
    replace('#include "hle.h"\n', '#include "hle.h"\n#include "compat_guest.h"\n')
    text = '#include "events.h"\n' + text
else:
    raise SystemExit(f'unknown donor: {source.name}')
target.write_text(text)
