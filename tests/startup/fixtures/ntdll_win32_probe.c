/* Owned freestanding PE32 fixture; no Windows SDK or CRT is needed. */
typedef unsigned U32;
#define WIN __attribute__((stdcall))
#define IMPORT(ret, name, args) extern ret WIN name args __asm__("_" #name)
IMPORT(void *, LoadLibraryA, (const char *));
IMPORT(void *, LoadLibraryW, (const unsigned short *));
IMPORT(void *, GetModuleHandleA, (const char *));
IMPORT(void *, GetProcAddress, (void *, const char *));
IMPORT(void *, GetCurrentThread, (void));
IMPORT(U32, GetCurrentThreadId, (void));
IMPORT(U32, GetCurrentProcessId, (void));
IMPORT(U32, GetLastError, (void));
IMPORT(void, SetLastError, (U32));
IMPORT(int, SetThreadPriority, (void *, int));
IMPORT(int, FreeLibrary, (void *));
IMPORT(void, ExitProcess, (U32));
IMPORT(void *, GetStdHandle, (int));
IMPORT(int, WriteFile, (void *, const void *, U32, U32 *, void *));
IMPORT(void *, VirtualAlloc, (void *, U32, U32, U32));

typedef U32 (WIN *Query)(void *, U32, U32 *, U32, U32 *);
static Query query;
static void text(const char *s) {
    U32 n = 0, written;
    while (s[n]) ++n;
    WriteFile(GetStdHandle(-11), s, n, &written, 0);
}
static void hex(U32 value) {
    char out[10] = {' ',0,0,0,0,0,0,0,0,0};
    for (U32 i=8; i; --i) {
        out[i] = "0123456789abcdef"[value & 15];
        value >>= 4;
    }
    text(out);
}
static void sample(const char *label, void *thread, U32 cls, U32 size, int output, int length) {
    U32 info[8], len = 0x5a5a1234;
    for (U32 i=0; i<8; ++i) info[i] = len;
    SetLastError(len);
    U32 status = query(thread, cls, output ? info : 0, size, length ? &len : 0);
    U32 error = GetLastError();
    text(label); hex(status); hex(error); hex(len);
    for (U32 i=0; i<8; ++i) hex(info[i]);
    text("\n");
}
void entry(void) {
    void *start = GetModuleHandleA("ntdll.dll");
    static const unsigned short wide[] = {'n','T','d','L','l','.','D','l','L',0};
    SetLastError(0x5a5a1234);
    void *a = LoadLibraryA("NTDLL.DLL"), *w = LoadLibraryW(wide);
    U32 error = GetLastError();
    text("handles (before/A/W/error)"); hex((U32)start); hex((U32)a); hex((U32)w); hex(error); text("\n");
    query = (Query)GetProcAddress(a, "NtQueryInformationThread");
    if (!start || start != a || a != w || !query) ExitProcess(1);
    void *bad = GetProcAddress(a, "NtQueryInformationTHREAD");
    error = GetLastError();
    text("missing (proc/error)"); hex((U32)bad); hex(error); text("\n");
    U32 teb;
    __asm__("movl %%fs:0x18,%0" : "=r"(teb));
    text("identity (teb/pid/tid)"); hex(teb); hex(GetCurrentProcessId()); hex(GetCurrentThreadId()); text("\n");
    void *self = GetCurrentThread();
    sample("exact", self, 0, 28, 1, 1);
    sample("short", self, 0, 27, 1, 1);
    sample("long", self, 0, 29, 1, 1);
    sample("bad-handle", 0, 0, 28, 1, 1);
    sample("bad-class", self, 0x7fffffff, 28, 1, 1);
    sample("null-output", self, 0, 28, 0, 1);
    sample("null-length", self, 0, 28, 1, 0);
    U32 guarded[7] = {0x5a5a1234};
    U32 *readonly = VirtualAlloc(0, 4096, 0x3000, 2);
    if (readonly) {
        U32 status = query(self, 0, guarded, 28, readonly);
        text("readonly-length (status/first-word)"); hex(status); hex(guarded[0]); text("\n");
    }
    text("set-priority(+2)"); hex(SetThreadPriority(self, 2)); text("\n");
    sample("priority+2", self, 0, 28, 1, 1);
    text("free-A/W (result/result/remaining handle)");
    hex(FreeLibrary(a)); hex(FreeLibrary(w)); hex((U32)GetModuleHandleA("ntdll.dll")); text("\n");
    ExitProcess(0);
}
