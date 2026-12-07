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
    # Hardened guest heap. The donor keeps a 16-byte header before every block:
    # [p-16] capacity, [p-12] requested size, [p-8] and [p-4] unused. Three donor
    # defects can hand one address to two live guest objects, which is one of the
    # shapes behind an intermittent null virtual dispatch:
    #   1. ghfree() queued any pointer without checking that the block is live, so
    #      a double free put one address on the list twice.
    #   2. ghfree() accepted pointers outside the heap, so a stack or VirtualAlloc
    #      pointer was read as a header and its garbage capacity entered the list.
    #   3. Reuse never split an oversized block, so a large block satisfied a tiny
    #      request and the remainder was lost; with no coalescing the 256 MB region
    #      runs out and ghalloc starts returning 0.
    # [p-8] becomes a state word so a double free costs one load, not a list walk.
    HEAP = r'''#define ME2_HEAP_LIVE 0x32484C56u   /* 'VLH2' */
#define ME2_HEAP_FREE 0x32484652u   /* 'RFH2' */
#define ME2_HEAP_SPLIT_MIN 64u      /* split only if a header plus 48 bytes fit */
#define ME2_HEAP_MAX_WARN 32u
static int g_heap_noreuse = -1;
static unsigned g_heap_warned;

static void heap_init_mode(void) {
    if (g_heap_noreuse < 0) g_heap_noreuse = getenv("ME1_HEAP_NOREUSE") != NULL;
}
/* Bounded: a corrupt guest can reach these paths every frame. */
static void heap_warn(const char* what, uint32_t p, uint32_t v) {
    if (g_heap_warned >= ME2_HEAP_MAX_WARN) return;
    fprintf(stderr, "[hle] heap: %s (block %08x, value %08x)\n", what, p, v);
    if (++g_heap_warned == ME2_HEAP_MAX_WARN)
        fprintf(stderr, "[hle] heap: further heap warnings suppressed\n");
}
/* A pointer this allocator could have returned: inside the region, past the
   first header, and 16-aligned like every block ghalloc hands out. */
static int me2_heap_block(uint32_t p) {
    return p >= HEAP_LO + 16u && p < HEAP_HI && !(p & 15u);
}
static void heap_push_locked(uint32_t p, uint32_t cap) {
    FreeBlk* b = malloc(sizeof *b);
    wr32(p - 8, ME2_HEAP_FREE);
    if (!b) return;   /* host OOM: the block stays marked free and is not reused */
    b->p = p; b->size = cap; b->next = freelist; freelist = b;
}
static void ghfree_locked(uint32_t p) {
    uint32_t cap = rd32(p - 16);
    if (rd32(p - 8) == ME2_HEAP_FREE) {
        heap_warn("double free ignored, block is already on the free list", p, cap);
        return;
    }
    if (!cap || (cap & 15u) || (uint64_t)p + cap > HEAP_HI) {
        heap_warn("free ignored, header capacity is not a live block", p, cap);
        return;
    }
    if (g_heap_noreuse) { wr32(p - 8, ME2_HEAP_FREE); return; }   /* use-after-free debugging */
    heap_push_locked(p, cap);
}
static uint32_t ghalloc_locked(uint32_t size, int zero) {
    heap_init_mode();
    if (size > HEAP_HI - HEAP_LO) {   /* before rounding: (size+15)&~15 wraps to 0 */
        heap_warn("allocation larger than the whole guest heap refused", 0, size);
        return 0;
    }
    uint32_t need = (size + 15u) & ~15u; if (!need) need = 16;
    for (FreeBlk** pp = &freelist; *pp; pp = &(*pp)->next) {
        FreeBlk* b = *pp;
        if (b->size < need) continue;
        uint32_t p = b->p, cap = b->size;
        *pp = b->next; free(b);
        /* Return the tail instead of losing it: without this a megabyte block
           is consumed by a 16-byte request and never comes back. */
        if (cap - need >= ME2_HEAP_SPLIT_MIN) {
            uint32_t tail = p + need + 16u, tailcap = cap - need - 16u;
            wr32(tail - 16, tailcap);
            wr32(tail - 12, 0);
            heap_push_locked(tail, tailcap);
            cap = need;
        }
        wr32(p - 16, cap); wr32(p - 12, size); wr32(p - 8, ME2_HEAP_LIVE);
        if (zero) memset(M + p, 0, need);
        return p;
    }
    uint32_t p = heap_top + 16;
    if ((uint64_t)p + need > HEAP_HI) {
        fprintf(stderr, "[hle] heap: exhausted at %08x, %u bytes requested; HeapAlloc returns NULL\n",
                heap_top, size);
        return 0;
    }
    heap_top = p + need;
    wr32(p - 16, need); wr32(p - 12, size); wr32(p - 8, ME2_HEAP_LIVE);
    if (zero) memset(M + p, 0, need);
    return p;
}
void ghfree(uint32_t p) {
    heap_init_mode();
    if (!p) return;
    if (!me2_heap_block(p)) {
        heap_warn("free ignored, pointer is outside the guest heap", p, 0);
        return;
    }
    pthread_mutex_lock(&g_heap_mx);
    ghfree_locked(p);
    pthread_mutex_unlock(&g_heap_mx);
}
uint32_t ghsize(uint32_t p) { return me2_heap_block(p) ? rd32(p - 12) : 0; }
'''
    # Replace the donor allocator, free and size helpers in one block. The
    # forward declaration and the locking ghalloc wrapper above stay as they are.
    start = text.index('static uint32_t ghalloc_locked(uint32_t size, int zero) {\n    uint32_t need')
    end = text.index('uint32_t gstrdup(const char* s)')
    replace(text[start:end], HEAP)
    # A failed allocation must not be written through.
    replace('uint32_t gstrdup(const char* s) { uint32_t n = strlen(s) + 1, p = ghalloc(n, 0); memcpy(M + p, s, n); return p; }',
            'uint32_t gstrdup(const char* s) { uint32_t n = strlen(s) + 1, p = ghalloc(n, 0); if (!p) return 0; memcpy(M + p, s, n); return p; }')
    replace('    uint32_t n = strlen(s) + 1, p = ghalloc(2 * n, 0);\n',
            '    uint32_t n = strlen(s) + 1, p = ghalloc(2 * n, 0);\n    if (!p) return 0;\n')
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
    # Handle/export lookups also run under the HLE lock; taking the loader lock
    # there would reverse the order used by DllMain callbacks.
    replace('int attached, no_thread_calls;', '_Atomic int attached; int no_thread_calls, system_hle;')
    anchor = 'uint32_t hle_module_handle(const char* name) {'
    replace(anchor, '#include "system_dlls.inc"\n' + anchor)
    replace('    for (int i = 0; i < g_nreg; i++) if (!strcasecmp(base_name(g_reg[i].path), base_name(name))) return g_reg[i].m->base;',
            '''    for (int i = 0; i < g_nreg; i++) {
        int match = g_reg[i].system_hle ? system_module_name_matches(name,g_reg[i].path)
                                        : !strcasecmp(base_name(g_reg[i].path),base_name(name));
        if (match) return g_reg[i].attached < 0 ? 0 : g_reg[i].m->base;
    }''')
    replace('        uint32_t v = rt_find_export(g_reg[i].m, name);',
            '        if (g_reg[i].attached < 0) return 0;\n'
            '        uint32_t v = rt_find_export(g_reg[i].m, name);\n'
            '        if (!v && g_reg[i].system_hle) hle_set_last_error(rt_cur(),127); /* ERROR_PROC_NOT_FOUND */')
elif source.name == 'hle_input.c':
    # SDL reads these fields through hle_ui_cursor while the guest updates them.
    replace('int type, refs, acquired; uint32_t bufsize, coop, hevent;',
            '_Atomic int type, acquired; int refs; _Atomic uint32_t coop; uint32_t bufsize, hevent;')
    replace('    uint32_t unacq_ms;', '    _Atomic uint32_t unacq_ms;')
    replace('d->acquired = 0; d->unacq_ms = now_ms();', 'd->unacq_ms = now_ms(); d->acquired = 0;')
    replace('only plain ints are read.', 'only atomic fields are read.')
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
    replace('        if (self->terminated) { term = 1; break; }\n', '')
    replace('    for (;;) {\n        if (all) {',
            '    for (;;) {\n        if (thread_terminated(self)) { term = 1; break; }\n        if (all) {')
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
    replace('static int ui_trace(void) { static int t = -1;',
            'static int ui_trace(void) { static _Atomic int t = -1;')
    replace('static unsigned g_curlog;', 'static _Atomic unsigned g_curlog;')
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
/* Scoped trace for the texture upload path: 004b3070 locks a texture through the RHI vtable slot
 * (return site 004b322a) and 004b3410 then copies rows into the pointer it returned.  The RHI entry
 * is a ret 0x14 function, so the return address is already popped by the time we see eax again make
 * of it - keep the site on a small stack instead. */
#define P4B_DEPTH 64
static uint32_t p4b_stk_t[P4B_DEPTH], p4b_stk_tex[P4B_DEPTH], p4b_stk_mip[P4B_DEPTH];
static int p4b_n;
static void me2_trace_call(CPU* c, uint32_t t) {
    if (p4b_n < P4B_DEPTH) {
        p4b_stk_t[p4b_n] = t; p4b_stk_tex[p4b_n] = rd32(c->esp + 4); p4b_stk_mip[p4b_n] = rd32(c->esp + 8);
    }
    p4b_n++;
    if (rd32(c->esp) == 0x4b322au)
        fprintf(stderr, "[p4b] lock target=%08x tex=%08x mip=%08x a3=%08x a4=%08x\\n",
                t, rd32(c->esp + 4), rd32(c->esp + 8), rd32(c->esp + 0xcu), rd32(c->esp + 0x10u));
}
static void me2_trace_ret(CPU* c) {
    if (p4b_n > 0) p4b_n--;
    if (p4b_n < P4B_DEPTH && p4b_stk_t[p4b_n] == 0x9d5cf0u)
        fprintf(stderr, "[p4b] lock tex=%08x mip=%08x -> eax=%08x%s\\n",
                p4b_stk_tex[p4b_n], p4b_stk_mip[p4b_n], c->eax,
                (c->eax >= 0x00800000u && c->eax < 0x78000000u) ? "" : "  (OUTSIDE the guest arenas)");
}
''' + anchor)
    replace('''    e->fn(c);
}''', '''    me2_trace_call(c, t);
    e->fn(c);
    me2_trace_ret(c);
}''')
    replace('            uint32_t ret = rd32(c->esp);',
            '''            uint32_t ret = rd32(c->esp);
            {   /* frame of the function that made the failing call: [ebp+4] is its return address, and for
                 * memcpy [ebp+8]/[ebp+0xc]/[ebp+0x10] are dest/src/len.  Also dump memcpy's own jump table
                 * and the bytes just after it, so a self-overwriting copy is visible. */
                uint32_t bp = c->ebp;
                if (bp > 0x10000u && bp < 0x80000000u) {
                    Module* cm = rt_module_at(rd32(bp + 4));
                    fprintf(stderr, "  frame ebp=%08x ret=%08x [bp]=%08x [bp+8]=%08x [bp+0xc]=%08x [bp+0x10]=%08x caller=%s\\n",
                            bp, rd32(bp + 4), rd32(bp), rd32(bp + 8), rd32(bp + 0xc), rd32(bp + 0x10),
                            cm ? cm->name : "(no module)");
                }
                fprintf(stderr, "  memcpy table 78145124: %08x %08x %08x %08x | 78145210: %08x %08x %08x %08x\\n",
                        rd32(0x78145124u), rd32(0x78145128u), rd32(0x7814512cu), rd32(0x78145130u),
                        rd32(0x78145210u), rd32(0x78145214u), rd32(0x78145218u), rd32(0x7814521cu)); }''')
    anchor = 'void call_import(CPU* c, uint32_t slot) {\n'
    replace(anchor, '''/* memcpy issued from the ME2 texture row-copy loop 004b3410 (thunk 00d64448, return site 004b34d7
 * in the row loop / 004b3496 in the one-shot path).  The destination must be one of the locked
 * surfaces, i.e. inside a guest arena; anything else means the loop walked off its buffer. */
#define P4B_RING 8
static uint32_t p4b_ring[P4B_RING][3];
static unsigned p4b_ring_n;
static void me2_trace_memcpy(CPU* c) {
    uint32_t ret = rd32(c->esp);
    uint32_t dest, src, len;
    if (ret != 0x4b34d7u && ret != 0x4b3496u) return;
    dest = rd32(c->esp + 4u); src = rd32(c->esp + 8u); len = rd32(c->esp + 0xcu);
    p4b_ring[p4b_ring_n & (P4B_RING - 1u)][0] = dest;
    p4b_ring[p4b_ring_n & (P4B_RING - 1u)][1] = src;
    p4b_ring[p4b_ring_n & (P4B_RING - 1u)][2] = len;
    p4b_ring_n++;
    {   /* one line per 004b3410 invocation: the loop parameters and the mip descriptor it will walk */
        static uint32_t last_L;
        uint32_t L = c->esp + 0x10u;
        if (L != last_L) {
            static unsigned nloops;
            uint32_t th = rd32(L + 0x18u), ix = rd32(L + 0x1cu);
            uint32_t dst0 = rd32(L + 0x20u), a4v = rd32(L + 0x24u), rws = rd32(L + 0x10u);
            uint32_t mg = th > 0x10000u ? rd32(th + 0x2cu) : 0u;
            uint32_t ar = mg > 0x10000u ? rd32(mg + 0xc0u) : 0u;
            uint32_t de = ar > 0x10000u ? rd32(ar + ix * 4u) : 0u;
            last_L = L;
            if (rws > 0x10000u || nloops < 10u)
                fprintf(stderr, "[p4b] LOOP#%u this=%08x idx=%08x rows=%08x dest=%08x a4=%08x desc=%08x w=%08x h=%08x fmt=%02x rhi=%08x\\n",
                        nloops, th, ix, rws, dst0, a4v, de,
                        de > 0x10000u ? rd32(de + 0x34u) : 0u,
                        de > 0x10000u ? rd32(de + 0x38u) : 0u,
                        mg > 0x10000u ? rd8(mg + 0xd4u) : 0u,
                        th > 0x10000u ? rd32(th + 0xe4u) : 0u);
            nloops++;
        }
    }
    if (dest < 0x00800000u || dest >= 0x78000000u) {
        uint32_t a1 = rd32(c->esp + 0x28u), a2 = rd32(c->esp + 0x2cu), a4 = rd32(c->esp + 0x34u);
        uint32_t rows = rd32(c->esp + 0x20u);
        uint32_t mgr = a1 > 0x10000u ? rd32(a1 + 0x2cu) : 0u;
        uint32_t arr = mgr > 0x10000u ? rd32(mgr + 0xc0u) : 0u;
        uint32_t ob  = arr > 0x10000u ? rd32(arr + a2 * 4u) : 0u;
        fprintf(stderr, "[p4b] ROWCOPY dest=%08x src=%08x len=%08x rows_left=%08x obj=%08x idx=%08x a4=%08x destobj=%08x w=%08x h=%08x OUTSIDE THE ARENAS\\n",
                dest, src, len, rows, a1, a2, a4, ob,
                ob > 0x10000u ? rd32(ob + 0x34u) : 0u, ob > 0x10000u ? rd32(ob + 0x38u) : 0u);
        {   static int shown;
            if (!shown++) {
                uint32_t base3 = rd32(c->esp + 0x30u);
                fprintf(stderr, "[p4b]   obj=%08x mgr=%08x arr=%08x count=%08x fmt=%02x lock=%08x\\n",
                        a1, mgr, arr, mgr > 0x10000u ? rd32(mgr + 0xc4u) : 0u,
                        mgr > 0x10000u ? rd8(mgr + 0xd4u) : 0u, base3);
                if (arr > 0x10000u)
                    fprintf(stderr, "[p4b]   arr[]: %08x %08x %08x %08x %08x %08x\\n",
                            rd32(arr), rd32(arr + 4u), rd32(arr + 8u), rd32(arr + 0xcu),
                            rd32(arr + 0x10u), rd32(arr + 0x14u));
                if (ob > 0x10000u)
                    fprintf(stderr, "[p4b]   destobj: %08x %08x %08x %08x | %08x %08x %08x %08x\\n",
                            rd32(ob), rd32(ob + 4u), rd32(ob + 8u), rd32(ob + 0xcu),
                            rd32(ob + 0x30u), rd32(ob + 0x34u), rd32(ob + 0x38u), rd32(ob + 0x3cu));
            } }
    }
}
''' + anchor)
    replace('''    uint32_t t = rd32(slot);
    if (!t) {''', '''    uint32_t t;
    if (slot == 0xeef424u) me2_trace_memcpy(c);
    t = rd32(slot);
    if (!t) {''')
    anchor = 'void rt_fault(CPU* c, uint32_t eip, const char* why) {\n'
    replace(anchor, anchor + '    char fault[400];\n    snprintf(fault, sizeof fault, "Guest fault at %08x: %s", eip, why);\n    startup_error(fault);\n'
            '    { unsigned k = p4b_ring_n > P4B_RING ? p4b_ring_n - P4B_RING : 0u;\n'
            '      fprintf(stderr, "  last row copies (%u total):\\n", p4b_ring_n);\n'
            '      for (; k < p4b_ring_n; k++)\n'
            '          fprintf(stderr, "    dest=%08x src=%08x len=%08x\\n",\n'
            '                  p4b_ring[k & (P4B_RING - 1u)][0], p4b_ring[k & (P4B_RING - 1u)][1],\n'
            '                  p4b_ring[k & (P4B_RING - 1u)][2]); }\n')
    replace('#include "hle.h"\n', '#include "hle.h"\n#include "compat_guest.h"\n')
    text = '#include "events.h"\n' + text
else:
    raise SystemExit(f'unknown donor: {source.name}')
target.write_text(text)
