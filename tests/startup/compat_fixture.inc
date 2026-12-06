/* Exercise resolved thunks with a PE32 stack, including the callee cleanup. */
#include <sched.h>
static uint32_t compat_call(const char *dll, const char *name, int n, const uint32_t *args) {
    CPU *c=&g_cpu;
    uint32_t addr=hle_resolve_impl(dll,name), sp=c->esp;
    if (!addr) { fprintf(stderr,"missing HLE %s!%s\n",dll,name); exit(90); }
    for (int i=n-1;i>=0;i--) push32(c,args[i]);
    push32(c,0xfffffff0u);
    hle_invoke(c,addr);
    if (c->esp!=sp) { fprintf(stderr,"wrong stack cleanup for %s!%s\n",dll,name); exit(91); }
    return c->eax;
}
#define CALL(d,n,...) compat_call(d,n,sizeof((uint32_t[]){__VA_ARGS__})/4,(uint32_t[]){__VA_ARGS__})
#define K(n,...) CALL("kernel32.dll",n,__VA_ARGS__)
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr,"compat fixture line %d: %s\n",__LINE__,#expr); return 92; } } while (0)
static unsigned locale_calls;
static void edited_break_handler(CPU *c) {
    uint32_t rec=ARG(0), ctx=ARG(2);
    if (rd32(rec)!=0x80000003u) exit(95);
    wr32(ctx+0xb8,0x00401000);
    RET(0); c->esp+=4; /* ExceptionContinueExecution; x86 SEH handler is cdecl. */
}
static void locale_callback(CPU *c) {
    uint32_t p=ARG(0);
    if (rd16(p)=='0' && rd16(p+2)=='0' && rd16(p+4)=='0' && rd16(p+6)=='0' &&
        rd16(p+8)=='0' && rd16(p+10)=='4' && rd16(p+12)=='0' && rd16(p+14)=='9' && !rd16(p+16) &&
        K("GetUserDefaultLCID")==0x409) locale_calls++;
    RET(0); c->esp+=8;
}
static int test_compat(const char *name, const char *path) {
    rt_init();
    uint32_t p=ghalloc(1024,1), q=p+64;
    if (!strcmp(name,"pipe")) {
        CHECK(!K("CreatePipe",p,0,0,0) && K("GetLastError")==87);
        CHECK(K("CreatePipe",p,p+4,0,4096));
        uint32_t r=rd32(p), w=rd32(p+4);
        CHECK(r && w && r!=w && K("GetFileType",r)==3 && K("GetFileType",w)==3);
        memcpy(M+q,"test",4);
        CHECK(K("WriteFile",w,q,4,p+8,0) && rd32(p+8)==4);
        CHECK(K("PeekNamedPipe",r,q+8,2,p+8,p+12,p+16));
        CHECK(!memcmp(M+q+8,"te",2) && rd32(p+8)==2 && rd32(p+12)==4 && rd32(p+16)==0);
        CHECK(K("ReadFile",r,q+8,1,p+8,0) && rd32(p+8)==1 && rd8(q+8)=='t');
        CHECK(K("PeekNamedPipe",r,0,0,0,p+12,0) && rd32(p+12)==3);
        CHECK(K("ReadFile",r,q+8,12,p+8,0) && rd32(p+8)==3 && !memcmp(M+q+8,"est",3));
        CHECK(K("PeekNamedPipe",r,0,0,0,p+12,0) && rd32(p+12)==0);
        CHECK(!K("PeekNamedPipe",w,0,0,0,0,0) && K("GetLastError")==5);
        CHECK(K("CloseHandle",w));
        CHECK(!K("ReadFile",r,q,1,p+8,0) && K("GetLastError")==109);
        CHECK(K("CloseHandle",r));
        CHECK(!K("PeekNamedPipe",r,0,0,0,0,0) && K("GetLastError")==6);
    } else if (!strcmp(name,"pipe-large-read")) {
        const uint32_t size=49152, requested=32768;
        uint32_t src=ghalloc(size,0), dst=ghalloc(2*requested,0);
        CHECK(src && dst && K("CreatePipe",p,p+4,0,size*2));
        uint32_t r=rd32(p), w=rd32(p+4);
        for (uint32_t i=0;i<size;i++) wr8(src+i,(uint8_t)(i/16384*47+i));
        wr8(dst+size,0x5a);
        CHECK(K("WriteFile",w,src,size,p+8,0) && rd32(p+8)==size);
        CHECK(K("ReadFile",r,dst,requested,p+8,0) && rd32(p+8)==requested);
        CHECK(!memcmp(M+dst,M+src,requested));
        /* More requested than queued, with the writer still open: no wait for more data. */
        CHECK(K("ReadFile",r,dst+requested,requested,p+8,0) && rd32(p+8)==size-requested);
        CHECK(!memcmp(M+dst,M+src,size) && rd8(dst+size)==0x5a);
        CHECK(K("CloseHandle",w) && K("CloseHandle",r));
    } else if (!strcmp(name,"pipe-invalid")) {
        wr32(p,0xdeadbeef);
        CHECK(!K("CreatePipe",p,p+1,0,0) && K("GetLastError")==87 && rd32(p)==0xdeadbeef);
        CHECK(K("CreatePipe",p,p+4,0,0));
        uint32_t r=rd32(p), w=rd32(p+4);
        CHECK(!K("WriteFile",w,q,1,0,0) && K("GetLastError")==87);
        CHECK(K("WriteFile",w,q,1,p+8,0));
        CHECK(!K("ReadFile",r,q,1,0,0) && K("GetLastError")==87);
        CHECK(!K("PeekNamedPipe",r,q,4,q+1,p+8,0) && K("GetLastError")==87);
        CHECK(K("ReadFile",r,q,1,p+8,0) && rd32(p+8)==1);
        CHECK(!K("FlushFileBuffers",r) && K("GetLastError")==5);
        CHECK(!K("FlushFileBuffers",w) && K("GetLastError")==50);
        CHECK(K("CloseHandle",r) && K("CloseHandle",w));
        CHECK(!K("GetFileType",r) && K("GetLastError")==6);
        CHECK(!K("FlushFileBuffers",w) && K("GetLastError")==6);
    } else if (!strcmp(name,"protect")) {
        uint32_t a=K("VirtualAlloc",0,8192,0x2000,4);
        CHECK(a && K("VirtualQuery",a,p,28)==28 && rd32(p+16)==0x2000);
        CHECK(K("VirtualAlloc",a,4096,0x1000,4)==a);
        CHECK(!K("VirtualProtect",a+4095,2,2,q) && K("GetLastError")==487);
        wr32(q,0xdeadbeef);
        CHECK(!K("VirtualProtect",a+8,1,2,q) && K("GetLastError")==50 && rd32(q)==0xdeadbeef);
        CHECK(!K("VirtualProtect",a,4096,4,a+4096) && K("GetLastError")==998);
        CHECK(K("VirtualQuery",a,p,28)==28 && rd32(p+20)==4 && rd32(p+12)==4096);
        CHECK(K("VirtualProtect",a,4096,4,q) && rd32(q)==4);
        CHECK(!K("VirtualProtect",a,4096,7,q) && K("GetLastError")==87);
        CHECK(K("VirtualFree",a,4096,0x4000));
        CHECK(!K("VirtualProtect",a,1,4,q) && K("GetLastError")==487);
        CHECK(K("VirtualFree",a,0,0x8000));
        CHECK(K("VirtualQuery",a,p,28)==28 && rd32(p+16)==0x10000 && !rd32(p+4) && !rd32(p+20));
    } else if (!strcmp(name,"fixed-low-reservation")) {
        CHECK(!K("VirtualAlloc",0x2345,4096,0x2000,4) && K("GetLastError")==487);
        CHECK(!K("VirtualAlloc",0x2345,4096,0x3000,4) && K("GetLastError")==487);
        uint32_t a=K("VirtualAlloc",0,4096,0x2000,4);
        CHECK(a && K("VirtualFree",a,0,0x8000));
    } else if (!strcmp(name,"runtime-pages")) {
        uint32_t teb=g_cpu.fs_base, peb=rd32(teb+0x30);
        CHECK(teb==0x7ffde000 && peb==0x7ffdf000);
        const uint32_t bases[]={teb,peb};
        for (unsigned i=0;i<2;i++) {
            uint32_t page=bases[i];
            CHECK(K("VirtualQuery",page+128,p,28)==28 && rd32(p)==page && rd32(p+4)==page &&
                  rd32(p+12)==4096 && rd32(p+16)==0x1000 && rd32(p+20)==4 && rd32(p+24)==0x20000);
        }
        /* A checked output crosses exactly from the TEB into the PEB. */
        uint32_t scratch=peb-4;
        CHECK(K("VirtualQuery",peb,scratch,28)==28 && rd32(scratch)==peb && rd32(scratch+16)==0x1000);
        CHECK(K("VirtualQuery",teb-1,p,28)==28 && rd32(p+16)==0x10000);
        CHECK(K("VirtualQuery",peb+4096,p,28)==28 && rd32(p+16)==0x10000);
        CHECK(!K("VirtualQuery",peb,peb+4096-4,28) && K("GetLastError")==998);
    } else if (!strcmp(name,"vm-lifecycle")) {
        CHECK(!K("VirtualAlloc",0,4096,0x80000,4) && K("GetLastError")==87);
        CHECK(!K("VirtualAlloc",0,4096,0x3000,2) && K("GetLastError")==50);
        uint32_t a=K("VirtualAlloc",0x18001234,4096,0x3000,4);
        CHECK(a==0x18000000);
        CHECK(K("VirtualQuery",a,p,28)==28 && rd32(p+4)==a && rd32(p+16)==0x1000 && rd32(p+12)==0x3000);
        CHECK(!K("VirtualFree",a,0,0xc000) && K("GetLastError")==87);
        CHECK(!K("VirtualFree",a,1,0x8000) && K("GetLastError")==87);
        CHECK(!K("VirtualFree",a+4096,0,0x4000) && K("GetLastError")==87);
        CHECK(!K("VirtualFree",a+0xf000,0x2000,0x4000) && K("GetLastError")==487);
        CHECK(K("VirtualFree",a,0,0x4000));
        CHECK(K("VirtualQuery",a,p,28)==28 && rd32(p+16)==0x2000);
        CHECK(K("VirtualFree",a,0,0x8000));
        CHECK(!K("VirtualFree",a,0,0x8000) && K("GetLastError")==487);
    } else if (!strcmp(name,"guest-buffers")) {
        uint32_t a=K("VirtualAlloc",0,8192,0x2000,4);
        CHECK(a && K("VirtualAlloc",a,4096,0x1000,4)==a);
        uint32_t reserved=a+4096;
        CHECK(!K("VirtualQuery",a,0,28) && K("GetLastError")==998);
        CHECK(!K("VirtualQuery",a,reserved-16,28) && K("GetLastError")==998);
        CHECK(!K("VirtualQuery",a,UINT32_MAX-3,28) && K("GetLastError")==998);
        wr16(reserved,2001); wr16(reserved+2,2); wr16(reserved+6,3);
        CHECK(!K("SetLocalTime",reserved) && K("GetLastError")==998);
        wr8(reserved-1,'M'); wr8(reserved,0);
        CHECK(!K("GetDateFormatA",0x409,0,0,reserved-1,q,32) && K("GetLastError")==998);
        wr8(reserved-1,0);
        CHECK(K("GetDateFormatA",0x409,0,0,reserved-1,q,32)==1 && !rd8(q));
        CHECK(!K("GetTimeFormatA",0x409,0,0,0,reserved,32) && K("GetLastError")==998);
        wr32(p,reserved); wr32(p+4,q);
        CHECK(CALL("faultrep.dll","ReportFault",p,0)==3 && K("GetLastError")==998);
        wr32(p,q); wr32(p+4,reserved-64);
        CHECK(CALL("faultrep.dll","ReportFault",p,0)==3 && K("GetLastError")==998);
        CHECK(K("VirtualFree",a,0,0x8000));
    } else if (!strcmp(name,"affinity")) {
        uint32_t process=K("GetCurrentProcess");
        CHECK(K("GetProcessAffinityMask",process,p,q));
        uint32_t original=rd32(p), all=rd32(q);
        CHECK(all && original==all);
        CHECK(K("SetProcessAffinityMask",process,all & -all));
        CHECK(K("GetProcessAffinityMask",process,p,q) && rd32(p)==(all & -all) && rd32(q)==all);
        CHECK(!K("SetProcessAffinityMask",process,0) && K("GetLastError")==87);
        CHECK(!K("GetProcessAffinityMask",42,p,q) && K("GetLastError")==6);
        CHECK(K("SetProcessAffinityMask",process,original));
        cpu_set_t saved, narrowed;
        CHECK(!sched_getaffinity(0,sizeof saved,&saved));
        CPU_ZERO(&narrowed);
        for (int i=0;i<CPU_SETSIZE;i++) if (CPU_ISSET(i,&saved)) { CPU_SET(i,&narrowed); break; }
        CHECK(!sched_setaffinity(0,sizeof narrowed,&narrowed));
        int stable=K("GetProcessAffinityMask",process,p,q) && rd32(p)==original && rd32(q)==all;
        CHECK(!sched_setaffinity(0,sizeof saved,&saved) && stable);
    } else if (!strcmp(name,"clock")) {
        time_t before=time(NULL);
        wr16(p,2001); wr16(p+2,2); wr16(p+6,3); wr16(p+8,4);
        CHECK(K("SetLocalTime",p));
        K("GetLocalTime",q);
        CHECK(rd16(q)==2001 && rd16(q+2)==2 && rd16(q+6)==3 && rd16(q+8)==4);
        K("GetSystemTimeAsFileTime",q);
        CHECK(rd64(q)/10000000u==12625646400ull || rd64(q)/10000000u==12625646401ull);
        uint64_t start=rd64(q);
        struct timespec delay={0,50000000};
        while (nanosleep(&delay,&delay) && errno==EINTR) {}
        K("GetSystemTimeAsFileTime",q);
        CHECK(rd64(q)>=start+490000 && rd64(q)<start+30000000);
        CHECK(llabs(time(NULL)-before)<5);
        wr16(p+6,30);
        CHECK(!K("SetLocalTime",p) && K("GetLastError")==87);
    } else if (!strcmp(name,"kernel-table")) {
        CHECK(K("GetSystemDirectoryW",0,0)==20);
        CHECK(K("GetSystemDirectoryW",p,20)==19 && rd16(p)=='C' && rd16(p+38)==0);
        uint32_t root=hle_wstr("C:\\"), bad=hle_wstr("Z:\\");
        CHECK(!K("GetVolumeInformationW",bad,0,0,0,0,0,0,0) && K("GetLastError")==3);
        CHECK(K("GetVolumeInformationW",root,0,0,p,p+4,p+8,q,32) && rd32(p+4)>0 && rd16(q));
        wr32(p,63);
        CHECK(!K("GlobalMemoryStatusEx",p) && K("GetLastError")==87);
        wr32(p,64);
        CHECK(K("GlobalMemoryStatusEx",p) && rd32(p+4)<=100 && rd64(p+8)>0 && rd64(p+16)<=rd64(p+8));
        uint32_t heap=K("GetProcessHeap");
        CHECK(!K("HeapCompact",42,0) && K("GetLastError")==6);
        uint32_t first=K("HeapAlloc",heap,0,16), second=K("HeapAlloc",heap,0,16), guard=K("HeapAlloc",heap,0,16);
        CHECK(first && second && guard);
        CHECK(K("HeapFree",heap,0,first) && K("HeapFree",heap,0,second));
        CHECK(K("HeapCompact",heap,0)>0);
        CHECK(K("HeapAlloc",heap,0,48)==first);
        CHECK(K("IsDBCSLeadByteEx",932,0x81) && !K("IsDBCSLeadByteEx",932,0xa0));
        CHECK(K("IsDBCSLeadByteEx",950,0xfe) && !K("IsDBCSLeadByteEx",0,0x81));
        CHECK(!K("Beep",36,10) && K("GetLastError")==87);
        CHECK(!K("Beep",440,10) && K("GetLastError")==50);
        memset(M+p,0,16); wr16(p,2001); wr16(p+2,2); wr16(p+6,3); wr16(p+8,16); wr16(p+10,5); wr16(p+12,6);
        CHECK(K("GetDateFormatA",0x409,0,p,0,0,0)==9);
        CHECK(K("GetDateFormatA",0x409,0,p,0,q,32)==9 && !strcmp(GSTR(q),"2/3/2001"));
        CHECK(K("GetTimeFormatA",0x409,0,p,0,q,32)==11 && !strcmp(GSTR(q),"4:05:06 PM"));
        CHECK(K("GetDateFormatA",0x400,0,p,gstrdup("ddd, yyyy-MM-dd"),q,32)==16 &&
              !strcmp(GSTR(q),"Sat, 2001-02-03"));
        CHECK(K("GetTimeFormatA",0x800,0x0e,p,0,q,32)==6 && !strcmp(GSTR(q),"16:05"));
        CHECK(!K("GetDateFormatA",0x409,0,p,0,q,2) && K("GetLastError")==122);
        CHECK(!K("GetTimeFormatA",0x0411,0,p,0,q,32) && K("GetLastError")==87);
    } else if (!strcmp(name,"heap-frontier")) {
        uint32_t heap=K("GetProcessHeap");
        uint32_t first=K("HeapAlloc",heap,0,16), second=K("HeapAlloc",heap,0,16);
        CHECK(first && second);
        CHECK(K("HeapFree",heap,0,first) && K("HeapFree",heap,0,second));
        CHECK(K("HeapCompact",heap,0)==48);
        CHECK(K("HeapAlloc",heap,0,64)==first);
    } else if (!strcmp(name,"heap-compact")) {
        uint32_t heap=K("GetProcessHeap");
        CHECK(K("HeapCompact",heap,0)==0 && K("GetLastError")==0);
        uint32_t first=K("HeapAlloc",heap,0,16), second=K("HeapAlloc",heap,0,16);
        CHECK(first && second);
        CHECK(K("HeapFree",heap,0,first) && K("HeapFree",heap,0,second));
        CHECK(K("HeapCompact",heap,0)==48);
        CHECK(K("HeapAlloc",heap,0,48)==first);
    } else if (!strcmp(name,"system")) {
        CHECK(CALL("msvcrt.dll","_getdrives")==4 && K("GetLogicalDrives")==4);
        CHECK(CALL("netapi32.dll","Netbios",0)==0x07);
        wr8(p,0x37); wr32(p+4,q); wr16(p+8,255);
        CHECK(CALL("netapi32.dll","Netbios",p)==1 && rd8(p+1)==1 && rd8(p+49)==1);
        wr16(p+8,256); wr8(q,0xff); wr8(q+255,0xff); wr8(q+256,0xff);
        CHECK(CALL("netapi32.dll","Netbios",p)==0 && !rd8(p+1) && !rd8(p+49) &&
              !rd8(q) && !rd8(q+255) && rd8(q+256)==0xff);
        wr8(p,0x32);
        CHECK(CALL("netapi32.dll","Netbios",p)==0x3f && rd8(p+1)==0x3f && rd8(p+49)==0x3f);
        CHECK(!CALL("wininet.dll","InternetGetConnectedState",p,1) && K("GetLastError")==87);
        wr32(p,0xffffffffu);
        unsigned verdict=CALL("wininet.dll","InternetGetConnectedState",p,0);
        CHECK((verdict==1 && rd32(p)==2) || (verdict==0 && rd32(p)==0x20));
        CHECK(CALL("faultrep.dll","ReportFault",0,0)==3 && K("GetLastError")==87);
        wr32(p,q); wr32(p+4,q+80); wr32(q,0xc0000005);
        CHECK(CALL("faultrep.dll","ReportFault",p,0)==4);
    } else if (!strcmp(name,"locale")) {
        static const FuncEntry funcs[]={{0x00401000,locale_callback,0}};
        static Module m={.name="locale-fixture",.base=0x00401000,.size=16,.funcs=funcs,.nfuncs=1};
        CHECK(path && rt_try_load_module(&m,path));
        CHECK(!K("EnumSystemLocalesW",0,1) && K("GetLastError")==87);
        CHECK(!K("EnumSystemLocalesW",m.base,3) && K("GetLastError")==1004 && locale_calls==0);
        CHECK(K("EnumSystemLocalesW",m.base,4) && locale_calls==0);
        CHECK(K("EnumSystemLocalesW",m.base,1) && locale_calls==1);
        CHECK(K("EnumSystemLocalesW",m.base,0) && locale_calls==2);
        CHECK(!K("EnumSystemLocalesW",m.base+1,1) && K("GetLastError")==87 && locale_calls==2);
        uint32_t sp=g_cpu.esp, limit=rd32(g_cpu.fs_base+8);
        g_cpu.esp=limit+20;
        int rejected=!K("EnumSystemLocalesW",m.base,1) && K("GetLastError")==998;
        g_cpu.esp=sp;
        CHECK(rejected && locale_calls==2);
    } else if (!strcmp(name,"break-short-stack")) {
        g_cpu.esp=rd32(g_cpu.fs_base+8)+0x200;
        K("DebugBreak"); return 93;
    } else if (!strcmp(name,"break-edit")) {
        static const FuncEntry funcs[]={{0x00401000,edited_break_handler,0}};
        static Module m={.name="break-fixture",.base=0x00401000,.size=16,.funcs=funcs,.nfuncs=1};
        CHECK(path && rt_try_load_module(&m,path));
        wr32(p,UINT32_MAX); wr32(p+4,m.base); wr32(g_cpu.fs_base,p);
        K("DebugBreak"); return 93;
    } else if (!strcmp(name,"break")) {
        K("DebugBreak"); return 93;
    } else if (!strcmp(name,"fatal")) {
        K("FatalAppExitA",0,gstrdup("fixture fatal message")); return 93;
    } else return 94;
    return 0;
}
#undef CHECK
#undef K
#undef CALL
