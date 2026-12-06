/* Included in the owning adapted HLE translation units. */
#include "compat_guest.h"

#if defined(ME2_KERNEL_VMEM)
/* Zero denotes reserved, not committed. These are guest metadata, not host
 * permissions: generated C shares the flat arena with the HLE. */
static uint8_t g_page_protect[0x78000000u/4096];

/* Like precompiled images, HLE modules occupy a permanent guest range. */
uint32_t me2_reserve_module_range(uint32_t *size) {
    uint64_t reserve=((uint64_t)*size+GRAN-1)&~(uint64_t)(GRAN-1);
    if (!*size || reserve>0x78000000u) return 0;
    pthread_mutex_lock(&g_vm_mx);
    vm_init();
    uint32_t base=carve(0,(uint32_t)reserve,1);
    pthread_mutex_unlock(&g_vm_mx);
    if (base) *size=(uint32_t)reserve;
    return base;
}

int me2_valid_protect(uint32_t p) {
    /* No guard/cache/write-copy behavior in the virtual private allocator. */
    return p==1 || p==2 || p==4 || p==0x10 || p==0x20 || p==0x40;
}

void me2_VirtualAlloc(CPU *c) {
    uint32_t a=ARG(0), size=ARG(1), type=ARG(2), prot=ARG(3);
    if (!size || !me2_valid_protect(prot) || !(type&0x3000u) || (type&~0x103000u))
        return me2_win_fail(c,87);
    if ((type&0x1000u) && prot!=4) return me2_win_fail(c,50);
    uint32_t r=me2_vmem_alloc(a,size,type,prot);
    if (!r) return me2_win_fail(c,a ? 487 : 8);
    RET(r);
}

uint32_t me2_vmem_alloc(uint32_t addr, uint32_t size, uint32_t type, uint32_t prot) {
    if (!size || !(type&0x3000u) || (type&~0x103000u) || ((type&0x1000u) && prot!=4)) return 0;
    /* carve(0, ...) means choose an address, not a fixed reservation at zero. */
    if (addr && addr<GRAN) return 0;
    uint64_t end=((uint64_t)addr+size+4095)&~UINT64_C(4095);
    uint64_t reserve=((uint64_t)size+(addr&(GRAN-1))+GRAN-1)&~(uint64_t)(GRAN-1);
    if (end>0x78000000u || reserve>0x78000000u) return 0;
    pthread_mutex_lock(&g_vm_mx); vm_init();
    uint32_t r=0, base;
    int i=addr ? res_find(addr) : -1;
    if (i>=0) {
        if (!(type&0x2000u) && end<=g_res[i].base+g_res[i].size) r=addr&~4095u;
    } else if ((!addr || (type&0x2000u)) && g_nres<(int)(sizeof g_res/sizeof g_res[0])) {
        base=carve(addr&~(GRAN-1),reserve,(type&0x100000u)!=0);
        if (base) {
            res_add(base,reserve);
            g_res[res_find(base)].protect=prot;
            r=base;
            if (!addr) end+=base;
        }
    }
    if (r && (type&0x1000u))
        for (uint32_t pg=r/4096; pg<end/4096; pg++)
            if (!g_page_protect[pg]) g_page_protect[pg]=prot;
    pthread_mutex_unlock(&g_vm_mx);
    return r;
}
uint32_t hle_vmem_alloc(uint32_t addr, uint32_t size, uint32_t type) {
    return me2_vmem_alloc(addr,size,type,4);
}

int hle_vmem_free(uint32_t addr, uint32_t size, uint32_t type) {
    if ((type!=0x4000 && type!=0x8000) || (type==0x8000 && size)) return 0;
    pthread_mutex_lock(&g_vm_mx);
    int i=res_find(addr), ok=0;
    if (i>=0) {
        Res *r=&g_res[i];
        uint32_t first=addr&~4095u, end=r->base+r->size;
        uint64_t last=size ? ((uint64_t)addr+size+4095)&~UINT64_C(4095) : end;
        if ((size || addr==r->base) && last<=end && (type!=0x8000 || addr==r->base)) {
            memset(g_page_protect+first/4096,0,(last-first)/4096);
            host_release(first,last-first);
            if (type==0x8000) {
                give_back(r->base,end); g_reserved-=r->size;
                memmove(r,r+1,(g_nres-i-1)*sizeof *r); g_nres--;
            }
            ok=1;
        }
    }
    pthread_mutex_unlock(&g_vm_mx);
    return ok;
}

void me2_VirtualFree(CPU *c) {
    uint32_t a=ARG(0), size=ARG(1), type=ARG(2), base, length;
    if ((type!=0x4000 && type!=0x8000) || (type==0x8000 && size) ||
        (type==0x4000 && !size && hle_vmem_query(a,&base,&length) && a!=base)) return me2_win_fail(c,87);
    if (!hle_vmem_free(a,size,type)) return me2_win_fail(c,487);
    RET(1);
}

typedef struct { uint32_t page, base, alloc, bytes, state, prot, type; } Me2Page;

/* Bounded PE section inspection. All offsets are local before use, and
 * unrecognized image areas are readable only (never trusted writable). */
static uint32_t me2_image_prot(const Module *m, uint32_t a) {
    if (m->size<64 || rd16(m->base)!=0x5a4d) return 2;
    uint32_t pe=rd32(m->base+60);
    if ((uint64_t)pe+24>m->size || rd32(m->base+pe)!=0x4550) return 2;
    uint32_t count=rd16(m->base+pe+6);
    uint64_t sections=(uint64_t)pe+24+rd16(m->base+pe+20);
    if (sections+(uint64_t)count*40>m->size || count>96) return 2;
    uint32_t offset=a-m->base;
    for (uint32_t i=0;i<count;i++) {
        uint32_t s=m->base+sections+i*40, start=rd32(s+12), len=rd32(s+8), flags=rd32(s+36);
        if (offset>=start && (uint64_t)offset<(((uint64_t)start+len+4095)&~UINT64_C(4095))) {
            if (flags&0x20000000u) return flags&0x80000000u ? 0x40 : flags&0x40000000u ? 0x20 : 0x10;
            return flags&0x80000000u ? 4 : flags&0x40000000u ? 2 : 1;
        }
    }
    return 2;
}

static Me2Page me2_page_locked(uint32_t a, int query) {
    uint32_t page=a&~4095u;
    Me2Page q={.page=page,.bytes=4096,.state=0x10000};
    const Module *m=rt_module_at(a);
    if (m) return (Me2Page){page,m->base,0x80,4096,0x1000,me2_image_prot(m,a),0x1000000};
    int i=res_find(a);
    if (i>=0) {
        Res *r=&g_res[i];
        uint32_t first=page/4096, end=first+1, prot=g_page_protect[first];
        while (query && end<(r->base+r->size)/4096 && g_page_protect[end]==prot) end++;
        return (Me2Page){page,r->base,r->protect,(end-first)*4096,prot ? 0x1000 : 0x2000,prot,0x20000};
    }
    uint32_t heap_end=me2_heap_end();
    if (a>=0x20000000u && a<heap_end)
        return (Me2Page){page,0x20000000u,4,((heap_end+4095u)&~4095u)-page,0x1000,4,0x20000};
    if (a>=0x100000u && a<0x400000u)
        return (Me2Page){page,0x100000u,4,0x400000u-page,0x1000,4,0x20000};
    if (me2_main_control_page(a))
        return (Me2Page){page,page,4,4096,0x1000,4,0x20000};
    for (int j=0;query && j<g_nfree;j++) if (a>=g_free[j].lo && a<g_free[j].hi) {
        q.bytes=g_free[j].hi-page; break;
    }
    return q;
}

static int me2_access_locked(uint32_t p, size_t n, int write) {
    if (!me2_guest_span(p,n)) return 0;
    while (n) {
        Me2Page q=me2_page_locked(p,0);
        if (q.state!=0x1000 || (q.prot!=4 && q.prot!=0x40 && (write || (q.prot!=2 && q.prot!=0x20))))
            return 0;
        size_t step=4096-(p&4095u);
        const Module *m=rt_module_at(p);
        if (m && m->size-(p-m->base)<step) step=m->size-(p-m->base);
        if (step>=n) break;
        n-=step; p+=step;
    }
    return 1;
}

int me2_guest_access(uint32_t p, size_t n, int write) {
    pthread_mutex_lock(&g_vm_mx);
    int ok=me2_access_locked(p,n,write);
    pthread_mutex_unlock(&g_vm_mx);
    return ok;
}
int me2_guest_read(void *dst, uint32_t src, size_t n) {
    pthread_mutex_lock(&g_vm_mx);
    int ok=me2_access_locked(src,n,0);
    if (ok) memcpy(dst,M+src,n);
    pthread_mutex_unlock(&g_vm_mx);
    return ok;
}
int me2_guest_write(uint32_t dst, const void *src, size_t n) {
    pthread_mutex_lock(&g_vm_mx);
    int ok=me2_access_locked(dst,n,1);
    if (ok) memcpy(M+dst,src,n);
    pthread_mutex_unlock(&g_vm_mx);
    return ok;
}
int me2_guest_write_pair(uint32_t a, uint32_t av, uint32_t b, uint32_t bv) {
    pthread_mutex_lock(&g_vm_mx);
    int ok=me2_access_locked(a,4,1) && me2_access_locked(b,4,1);
    if (ok) { wr32(a,av); wr32(b,bv); }
    pthread_mutex_unlock(&g_vm_mx);
    return ok;
}
int me2_guest_string(char *dst, uint32_t src, size_t cap) {
    int ok=0;
    pthread_mutex_lock(&g_vm_mx);
    for (size_t i=0;i<cap && (uint64_t)src+i<=UINT32_MAX && me2_access_locked(src+i,1,0);i++) {
        dst[i]=rd8(src+i);
        if (!dst[i]) { ok=1; break; }
    }
    pthread_mutex_unlock(&g_vm_mx);
    return ok;
}

void me2_VirtualQuery(CPU *c) {
    uint32_t a=ARG(0), p=ARG(1);
    if (ARG(2)<28) return me2_win_fail(c,24);
    if (a>=0x80000000u) return me2_win_fail(c,87);
    pthread_mutex_lock(&g_vm_mx); vm_init();
    Me2Page q=me2_page_locked(a,1);
    int ok=me2_access_locked(p,28,1);
    if (ok) {
        wr32(p,q.page); wr32(p+4,q.base); wr32(p+8,q.alloc); wr32(p+12,q.bytes);
        wr32(p+16,q.state); wr32(p+20,q.prot); wr32(p+24,q.type);
    }
    pthread_mutex_unlock(&g_vm_mx);
    if (!ok) return me2_win_fail(c,998);
    RET(28);
}

void me2_VirtualProtect(CPU *c) {
    uint32_t a=ARG(0), n=ARG(1), prot=ARG(2), out=ARG(3);
    if (!n || !me2_valid_protect(prot)) return me2_win_fail(c,87);
    uint64_t end=((uint64_t)a+n+4095)&~UINT64_C(4095);
    pthread_mutex_lock(&g_vm_mx);
    int i=res_find(a);
    uint32_t error=487;
    if (i>=0 && end<=g_res[i].base+g_res[i].size) {
        uint32_t first=a/4096, last=end/4096, pg=first;
        while (pg<last && g_page_protect[pg]) pg++;
        if (pg==last) {
            if (!me2_access_locked(out,4,1)) error=998;
            else if (prot!=4) error=50; /* cannot enforce changes in generated code */
            else { wr32(out,4); error=0; } /* already read/write */
        }
    } else if (i<0 && me2_page_locked(a,0).state==0x1000) {
        error=50; /* image, stack and heap permissions cannot be changed here */
    }
    pthread_mutex_unlock(&g_vm_mx);
    if (error) return me2_win_fail(c,error);
    RET(1);
}

uint64_t me2_vmem_available(void) {
    pthread_mutex_lock(&g_vm_mx); vm_init();
    uint64_t available=0;
    for (int i=0;i<g_nfree;i++) available+=g_free[i].hi-g_free[i].lo;
    pthread_mutex_unlock(&g_vm_mx);
    return available;
}
#endif

#if defined(ME2_KERNEL_SEH)
static void k_DebugBreak(CPU *c) {
    uint32_t sp=c->esp, bounds[2], ret;
    Area a=area_below(sp);
    /* dispatch starts the guest handler at a.base-16, with four arguments
     * and a return address pushed below that point. Check before any store. */
    const uint32_t handler_frame=16+5*4;
    if (sp<0x400u+15+handler_frame || c->fs_base>UINT32_MAX-4 ||
        !me2_guest_read(bounds,c->fs_base+4,sizeof bounds) ||
        a.base-handler_frame<bounds[1] || (uint64_t)sp+4>bounds[0] ||
        !me2_guest_access(a.base-handler_frame,sp-(a.base-handler_frame),1) ||
        !me2_guest_read(&ret,sp,4)) {
        fputs("[seh] DebugBreak: insufficient guest stack\n",stderr);
        exit(3);
    }
    fill_rec(a.rec,0x80000003u,0,ret,0,NULL);
    fill_ctx(c,a.ctx,ret,sp+4);
    if (!dispatch(c,&a)) unhandled(c,&a);
    /* A generated C call can only return to its existing continuation. */
    if (rd32(a.ctx+0xb8)!=ret || rd32(a.ctx+0xc4)!=sp+4)
        rt_fault(c,ret,"DebugBreak: unsupported CONTEXT control transfer");
    c->eax=rd32(a.ctx+0xb0); c->ecx=rd32(a.ctx+0xac); c->edx=rd32(a.ctx+0xa8);
    c->ebx=rd32(a.ctx+0xa4); c->esi=rd32(a.ctx+0xa0); c->edi=rd32(a.ctx+0x9c);
    c->ebp=rd32(a.ctx+0xb4); c->esp=sp;
}
#endif

#if defined(ME2_KERNEL_CLOCK)
/* The donor's guest timezone is UTC. Anchor the virtual wall clock to the
 * monotonic clock after a set, never change the host's time or timezone. */
static pthread_mutex_t me2_clock_lock=PTHREAD_MUTEX_INITIALIZER;
static int me2_clock_set;
static struct timespec me2_clock_base, me2_clock_mono;

void me2_guest_realtime(struct timespec *ts) {
    pthread_mutex_lock(&me2_clock_lock);
    if (!me2_clock_set) clock_gettime(CLOCK_REALTIME,ts);
    else {
        clock_gettime(CLOCK_MONOTONIC,ts);
        ts->tv_sec+=me2_clock_base.tv_sec-me2_clock_mono.tv_sec;
        ts->tv_nsec+=me2_clock_base.tv_nsec-me2_clock_mono.tv_nsec;
        if (ts->tv_nsec<0) { ts->tv_sec--; ts->tv_nsec+=1000000000; }
        if (ts->tv_nsec>=1000000000) { ts->tv_sec++; ts->tv_nsec-=1000000000; }
    }
    pthread_mutex_unlock(&me2_clock_lock);
}

static int me2_calendar(const uint16_t st[8], int date, int time, struct tm *tm) {
    memset(tm,0,sizeof *tm);
    if (date) {
        int y=st[0], m=st[1], d=st[3];
        if (y<1601 || y>30827 || m<1 || m>12 || d<1 || d>31) return 0;
        utc_tm(days_from_civil(y,m,d)*86400,tm);
        if (tm->tm_year!=y-1900 || tm->tm_mon!=m-1 || tm->tm_mday!=d) return 0;
    }
    if (time) {
        tm->tm_hour=st[4]; tm->tm_min=st[5]; tm->tm_sec=st[6];
        if (tm->tm_hour>23 || tm->tm_min>59 || tm->tm_sec>59) return 0;
    }
    return 1;
}

static void k_SetLocalTime(CPU *c) {
    uint32_t p=ARG(0);
    struct tm tm;
    uint16_t st[8];
    if (!me2_guest_read(st,p,sizeof st)) return me2_win_fail(c,998);
    if (!me2_calendar(st,1,1,&tm) || st[7]>999) return me2_win_fail(c,87);
    pthread_mutex_lock(&me2_clock_lock);
    clock_gettime(CLOCK_MONOTONIC,&me2_clock_mono);
    me2_clock_base=(struct timespec){days_from_civil(tm.tm_year+1900,tm.tm_mon+1,tm.tm_mday)*86400+
                                    tm.tm_hour*3600+tm.tm_min*60+tm.tm_sec,st[7]*1000000L};
    me2_clock_set=1;
    pthread_mutex_unlock(&me2_clock_lock);
    RET(1);
}

static const char *const me2_months[]={"January","February","March","April","May","June",
    "July","August","September","October","November","December"};
static const char *const me2_days[]={"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};

static int me2_render_calendar(const char *fmt, const struct tm *tm, int date, unsigned flags,
                               char *out, size_t cap) {
    size_t off=0;
    int literal=0;
    for (size_t i=0;fmt[i];) {
        char ch=fmt[i], token[40];
        size_t used=1, n=1;
        const char *s=&fmt[i];
        if (ch=='\'') {
            if (fmt[i+1]=='\'') used=2;
            else { literal=!literal; i++; continue; }
        } else if (!literal && strchr(date ? "dMyg" : "hHmst",ch)) {
            while (fmt[i+used]==ch) used++;
            s=token;
            switch (ch) {
            case 'd':
                if (used>=3) { s=me2_days[tm->tm_wday]; n=used==3 ? 3 : strlen(s); break; }
                n=snprintf(token,sizeof token,"%0*d",(int)used,tm->tm_mday); break;
            case 'M':
                if (used>=3) { s=me2_months[tm->tm_mon]; n=used==3 ? 3 : strlen(s); break; }
                n=snprintf(token,sizeof token,"%0*d",(int)used,tm->tm_mon+1); break;
            case 'y':
                n=snprintf(token,sizeof token,"%0*d",used<3 ? (int)used : 4,
                           used<3 ? (tm->tm_year+1900)%100 : tm->tm_year+1900); break;
            case 'g': s="A.D."; n=4; break;
            case 'h': case 'H': {
                int hour=tm->tm_hour;
                if (ch=='h' && !(flags&8)) hour=hour%12 ? hour%12 : 12;
                n=snprintf(token,sizeof token,"%0*d",used==1 ? 1 : 2,hour); break;
            }
            case 'm': case 's':
                n=snprintf(token,sizeof token,"%0*d",used==1 ? 1 : 2,ch=='m' ? tm->tm_min : tm->tm_sec); break;
            case 't': s=tm->tm_hour<12 ? "AM" : "PM"; n=used==1 ? 1 : 2; break;
            }
        }
        if (n>=cap-off) return 0;
        memcpy(out+off,s,n); off+=n; i+=used;
    }
    out[off]=0;
    return (int)off+1;
}

static void me2_calendar_format(CPU *c, int date) {
    unsigned lcid=ARG(0), flags=ARG(1), p=ARG(2), pattern=ARG(3), out=ARG(4);
    int32_t cap=ARG(5);
    if (lcid!=0x409 && lcid!=0x400 && lcid!=0x800) return me2_win_fail(c,87);
    unsigned opt=flags & ~0x80000000u; /* LOCALE_NOUSEROVERRIDE: no overrides in this guest */
    if (cap<0 || (cap && !me2_guest_span(out,cap))) return me2_win_fail(c,87);
    if ((pattern && (date ? flags!=0 : (flags&~8u)!=0)) ||
        (date && opt!=0 && opt!=1 && opt!=2 && opt!=8) || (!date && (opt&~15u))) return me2_win_fail(c,1004);
    struct tm tm;
    if (p) {
        uint16_t st[8];
        if (!me2_guest_read(st,p,sizeof st)) return me2_win_fail(c,998);
        if (!me2_calendar(st,date,!date,&tm)) return me2_win_fail(c,87);
    }
    else { struct timespec ts; me2_guest_realtime(&ts); utc_tm(ts.tv_sec,&tm); }
    const char *fmt;
    char snapshot[512];
    if (pattern) {
        if (!me2_guest_string(snapshot,pattern,sizeof snapshot)) return me2_win_fail(c,998);
        fmt=snapshot;
    } else if (date) fmt=opt==2 ? "dddd, MMMM d, yyyy" : opt==8 ? "MMMM, yyyy" : "M/d/yyyy";
    else {
        static const char *const formats[]={"h:mm:ss tt","h tt","h:mm tt","h tt",
                                            "h:mm:ss","h","h:mm","h"};
        fmt=formats[opt&7];
    }
    char buf[2048];
    int n=me2_render_calendar(fmt,&tm,date,opt,buf,sizeof buf);
    if (!n || (cap && cap<n)) return me2_win_fail(c,122);
    if (cap && !me2_guest_write(out,buf,n)) return me2_win_fail(c,998);
    RET(n);
}
static void k_GetDateFormatA(CPU *c) { me2_calendar_format(c,1); }
static void k_GetTimeFormatA(CPU *c) { me2_calendar_format(c,0); }
#endif

#if defined(ME2_KERNEL_FILE_IO)
#include <limits.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

/* Use a half-shut-down stream socketpair to support a non-consuming peek
 * and SIGPIPE-free writes, but put both ends in the regular FHandle table. */
static void k_CreatePipe(CPU *c) {
    uint32_t r=ARG(0), w=ARG(1), sa=ARG(2), size=ARG(3);
    uint32_t attrs[3];
    if (!r || !w || me2_spans_overlap(r,4,w,4)) return me2_win_fail(c,87);
    if (!me2_guest_access(r,4,1) || !me2_guest_access(w,4,1) ||
        (sa && !me2_guest_read(attrs,sa,sizeof attrs))) return me2_win_fail(c,998);
    if (sa && attrs[0]!=12) return me2_win_fail(c,87);
    /* No guest child-process inheritance or security descriptor support. */
    if (sa && (attrs[1] || attrs[2])) return me2_win_fail(c,50);
    if (size>INT_MAX) return me2_win_fail(c,87);
    int fd[2];
    if (socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,fd)) return me2_win_fail(c,win_err(errno,1));
    if (shutdown(fd[0],SHUT_WR) || shutdown(fd[1],SHUT_RD) ||
        (size && setsockopt(fd[1],SOL_SOCKET,SO_SNDBUF,&size,sizeof size))) {
        int err=errno; close(fd[0]); close(fd[1]); return me2_win_fail(c,win_err(err,1));
    }
    pthread_mutex_lock(&g_fio_mx);
    FHandle *fr, *fw;
    uint32_t hr=fh_new(&fr), hw=hr ? fh_new(&fw) : 0;
    if (hw) {
        fr->fd=fd[0]; fr->pipe_end=1;
        fw->fd=fd[1]; fw->pipe_end=2; fw->writable=1;
    } else if (hr) fr->used=0;
    uint32_t error=hw ? 0 : 4;
    if (hw && !me2_guest_write_pair(r,hr,w,hw)) {
        fr->used=fw->used=0; error=998;
    }
    pthread_mutex_unlock(&g_fio_mx);
    if (error) { close(fd[0]); close(fd[1]); return me2_win_fail(c,error); }
    RET(1);
}

/* Caller holds g_fio_mx. I/O on a duplicate must not block while the
 * table lock (needed by CloseHandle and the other endpoint) is held. */
static int me2_pipe_dup(FHandle *f) { return fcntl(f->fd,F_DUPFD_CLOEXEC,0); }

/* A byte-mode read may return short when the socket has no more data. The
 * bounce buffer limits each copy, not the number of bytes in the API call. */
static uint32_t me2_pipe_read(int fd, uint32_t p, uint32_t n, uint32_t *done) {
    uint8_t scratch[16384];
    while (*done<n) {
        pthread_mutex_lock(&g_fio_mx);
        uint32_t error=0;
        int wait=0;
        while (*done<n) {
            uint32_t left=n-*done;
            ssize_t got=recv(fd,scratch,left<sizeof scratch ? left : sizeof scratch,MSG_DONTWAIT);
            if (got<0 && errno==EINTR) continue;
            if (got<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) { wait=!*done; break; }
            if (!got) { error=*done ? 0 : 109; break; }
            if (got<0) { error=win_err(errno,1); break; }
            if (!me2_guest_write(p+*done,scratch,got)) { error=998; break; }
            *done+=(uint32_t)got;
        }
        pthread_mutex_unlock(&g_fio_mx);
        if (!wait) return error;
        struct pollfd ready={fd,POLLIN,0};
        if (poll(&ready,1,-1)<0 && errno!=EINTR) return win_err(errno,1);
    }
    return 0;
}

static void me2_pipe_io(CPU *c, int fd, int writing) {
    uint32_t p=ARG(1), n=ARG(2), out=ARG(3), done=0, err=0;
    uint8_t scratch[16384];
    if (ARG(4) || !out || (n && !p) || me2_spans_overlap(p,n,out,4)) err=87;
    else if (!me2_guest_access(out,4,1) || (n && !me2_guest_access(p,n,!writing))) err=998;
    else if (!writing) err=me2_pipe_read(fd,p,n,&done);
    else while (done<n) {
        uint32_t chunk=n-done<sizeof scratch ? n-done : sizeof scratch;
        if (!me2_guest_read(scratch,p+done,chunk)) { err=998; break; }
        pthread_mutex_lock(&g_fio_mx);
        ssize_t got=send(fd,scratch,chunk,MSG_NOSIGNAL|MSG_DONTWAIT);
        int e=errno;
        pthread_mutex_unlock(&g_fio_mx);
        if (got<0 && e==EINTR) continue;
        if (got<0 && (e==EAGAIN || e==EWOULDBLOCK)) {
            struct pollfd wait={fd,POLLOUT,0};
            if (poll(&wait,1,-1)<0 && errno!=EINTR) { err=win_err(errno,1); break; }
            continue;
        }
        if (got==0 || (got<0 && e==EPIPE)) { err=109; break; }
        if (got<0) { err=win_err(e,1); break; }
        done+=(uint32_t)got;
    }
    close(fd);
    if (out && err!=87 && !me2_guest_write(out,&done,4)) err=998;
    if (err) return me2_win_fail(c,err);
    RET(1);
}

static void k_PeekNamedPipe(CPU *c) {
    uint32_t buf=ARG(1), cap=ARG(2), read=ARG(3), total=ARG(4), left=ARG(5);
    uint32_t dest[]={buf,read,total,left}, lengths[]={cap,4,4,4};
    for (unsigned i=0;i<4;i++) if (dest[i] && lengths[i]) {
        for (unsigned j=0;j<i;j++) if (dest[j] && me2_spans_overlap(dest[i],lengths[i],dest[j],lengths[j]))
            return me2_win_fail(c,87);
        if (!me2_guest_access(dest[i],lengths[i],1)) return me2_win_fail(c,998);
    }
    pthread_mutex_lock(&g_fio_mx);
    FHandle *f=fh_get(ARG(0));
    uint32_t err=!f || !f->pipe_end ? 6 : f->pipe_end!=1 ? 5 : 0;
    uint32_t got=0, zero=0;
    int available=0;
    if (!err) {
        char probe;
        /* Probe even without a requested buffer, to detect a closed writer. */
        ssize_t status;
        do { status=recv(f->fd,&probe,1,MSG_PEEK|MSG_DONTWAIT); } while (status<0 && errno==EINTR);
        if (status==0) err=109;
        else if (status<0 && errno!=EAGAIN && errno!=EWOULDBLOCK) err=win_err(errno,1);
        else if (ioctl(f->fd,FIONREAD,&available)) err=win_err(errno,1);
        else if (buf && cap && available>0) {
            size_t n=cap<(uint32_t)available ? cap : (uint32_t)available;
            void *scratch=malloc(n);
            if (!scratch) err=8;
            else {
                do { status=recv(f->fd,scratch,n,MSG_PEEK|MSG_DONTWAIT); } while (status<0 && errno==EINTR);
                if (status<0) err=win_err(errno,1);
                else if (!me2_guest_write(buf,scratch,status)) err=998;
                else got=status;
                free(scratch);
            }
        }
    }
    pthread_mutex_unlock(&g_fio_mx);
    if (err) return me2_win_fail(c,err);
    uint32_t queued=(uint32_t)available;
    if ((read && !me2_guest_write(read,&got,4)) || (total && !me2_guest_write(total,&queued,4)) ||
        (left && !me2_guest_write(left,&zero,4))) return me2_win_fail(c,998);
    RET(1);
}

static void k_WriteFile_(CPU *c);
static void k_WriteFile(CPU *c) {
    me2_hle_lock();
    pthread_mutex_lock(&g_fio_mx);
    FHandle *f=fh_get(ARG(0));
    if (!f || !f->pipe_end) {
        pthread_mutex_unlock(&g_fio_mx);
        k_WriteFile_(c);
        me2_hle_unlock();
        return;
    }
    int fd=f->pipe_end==2 ? me2_pipe_dup(f) : -1;
    uint32_t err=f->pipe_end!=2 ? 5 : fd<0 ? win_err(errno,1) : 0;
    pthread_mutex_unlock(&g_fio_mx);
    me2_hle_unlock();
    if (err) me2_win_fail(c,err); else me2_pipe_io(c,fd,1);
}

uint32_t me2_file_type(uint32_t h) {
    if (h>=0x10a && h<=0x10c) return 2;
    pthread_mutex_lock(&g_fio_mx);
    FHandle *f=fh_get(h);
    uint32_t type=f ? (f->pipe_end ? 3 : 1) : 0;
    pthread_mutex_unlock(&g_fio_mx);
    return type;
}

static void k_FlushFileBuffers(CPU *c) {
    uint32_t h=ARG(0);
    if (h==0x10b || h==0x10c) {
        if (fflush(stderr)) return me2_win_fail(c,win_err(errno,1));
        RET(1); return;
    }
    FHandle *f=fh_get(h);
    if (!f && h!=0x10a) return me2_win_fail(c,6);
    if (!f || !f->writable) return me2_win_fail(c,5);
    /* A pipe flush must wait for the peer to drain. Not implemented. */
    if (f->pipe_end) return me2_win_fail(c,50);
    if (fsync(f->fd)) return me2_win_fail(c,win_err(errno,1));
    RET(1);
}
#endif

#if defined(ME2_KERNEL_FILESYSTEM)
static void k_GetVolumeInformationW(CPU *c) {
    uint32_t root=ARG(0), label=ARG(1), lcap=ARG(2), fs=ARG(6), fcap=ARG(7);
    if (root) {
        if (!me2_guest_span(root,8)) return me2_win_fail(c,87);
        if ((rd16(root)!='C' && rd16(root)!='c') || rd16(root+2)!=':') return me2_win_fail(c,3);
        if (rd16(root+4)!='\\' || rd16(root+6)) return me2_win_fail(c,144);
    }
    if (!me2_optional_span(label,(uint64_t)lcap*2) || !me2_optional_span(fs,(uint64_t)fcap*2) ||
        !me2_optional_span(ARG(3),4) || !me2_optional_span(ARG(4),4) || !me2_optional_span(ARG(5),4))
        return me2_win_fail(c,87);
    if ((label && lcap<4) || (fs && fcap<6)) return me2_win_fail(c,234);
    ensure_init();
    struct statvfs v;
    if (statvfs(g_drive_c,&v) && statvfs(g_game,&v)) return me2_win_fail(c,win_err(errno,1));
    if (label) store("ME2",1,label,lcap);
    if (fs) store("ME2FS",1,fs,fcap); /* synthetic volume spanning the VFS mounts */
    if (ARG(3)) wr32(ARG(3),0x004d4532u);
    if (ARG(4)) wr32(ARG(4),(uint32_t)v.f_namemax);
    if (ARG(5)) wr32(ARG(5),2|4); /* case-preserving names; Unicode on disk */
    RET(1);
}
#endif

#if defined(ME2_KERNEL_WIN32)
uint32_t me2_heap_end(void) {
    pthread_mutex_lock(&g_heap_mx);
    uint32_t end=(heap_top+4095u)&~4095u;
    pthread_mutex_unlock(&g_heap_mx);
    return end;
}

static void k_GetSystemDirectoryW(CPU *c) {
    static const char path[]="C:\\WINDOWS\\system32";
    uint32_t p=ARG(0), cap=ARG(1);
    if (cap<sizeof path) { RET(sizeof path); return; }
    if (!me2_guest_span(p,sizeof path*2)) return me2_win_fail(c,87);
    for (unsigned i=0;i<sizeof path;i++) wr16(p+2*i,(uint8_t)path[i]);
    RET(sizeof path-1);
}

static void k_IsDBCSLeadByteEx(CPU *c) {
    unsigned b=(uint8_t)ARG(1);
    switch (ARG(0)) {
    case 932: RET((b>=0x81 && b<=0x9f) || (b>=0xe0 && b<=0xfc)); return;
    case 936: case 949: case 950: RET(b>=0x81 && b<=0xfe); return;
    case 1361: RET((b>=0x84 && b<=0xd3) || (b>=0xd8 && b<=0xde) || (b>=0xe0 && b<=0xf9)); return;
    }
    RET(0); /* the declared ACP/OEMCP and UTF-8 aren't DBCS */
}

static int me2_cmp_free_block(const void *a, const void *b) {
    uint32_t x=(*(FreeBlk *const *)a)->p, y=(*(FreeBlk *const *)b)->p;
    return (x>y)-(x<y);
}
static void k_HeapCompact(CPU *c) {
    if (ARG(0)!=0x00a00000u) return me2_win_fail(c,6);
    if (ARG(1)&~1u) return me2_win_fail(c,87);
    pthread_mutex_lock(&g_heap_mx);
    size_t n=0;
    for (FreeBlk *f=freelist;f;f=f->next) n++;
    FreeBlk **blocks=n ? malloc(n*sizeof *blocks) : NULL;
    if (n && !blocks) { pthread_mutex_unlock(&g_heap_mx); return me2_win_fail(c,8); }
    size_t i=0;
    for (FreeBlk *f=freelist;f;f=f->next) blocks[i++]=f;
    if (n) qsort(blocks,n,sizeof *blocks,me2_cmp_free_block);
    uint32_t largest=0;
    freelist=NULL;
    for (i=0;i<n;i++) {
        FreeBlk *f=blocks[i];
        while (i+1<n && f->p+f->size+16==blocks[i+1]->p) {
            FreeBlk *next=blocks[++i]; f->size+=16+next->size; free(next);
        }
        if (f->size>largest) largest=f->size;
        /* Count the committed free run, not the unallocated space above it.
         * Rewind the frontier so a future allocation may span both. */
        if (f->p+f->size==heap_top) { heap_top=f->p-16; free(f); }
        else { f->next=freelist; freelist=f; }
    }
    free(blocks);
    pthread_mutex_unlock(&g_heap_mx);
    if (!largest) hle_set_last_error(c,0);
    RET(largest);
}

static void k_FatalAppExitA(CPU *c) {
    uint32_t msg=ARG(1);
    size_t limit=msg && UINT32_MAX-msg<4095 ? (size_t)UINT32_MAX-msg+1 : 4096;
    fprintf(stderr,"[hle] FatalAppExitA: %.*s\n",(int)limit,msg ? GSTR(msg) : "");
    /* Reuse the runner/guest exit hook and cleanup via the existing exit API. */
    wr32(c->esp+4,1);
    k_ExitProcess(c);
}
#endif

#if defined(ME2_KERNEL_SYSTEM)
#include <sys/sysinfo.h>
#include <pthread.h>
#include <sched.h>

static void k_EnumSystemLocalesW(CPU *c) {
    uint32_t cb=ARG(0), flags=ARG(1);
    if (!cb || !me2_guest_callback(cb)) return me2_win_fail(c,87);
    if ((flags&~7u) || (flags&3)==3) return me2_win_fail(c,1004);
    /* The guest installs and supports en-US and has no alternate sorts. */
    if (flags!=4) {
        static const uint16_t id[]={'0','0','0','0','0','4','0','9',0};
        uint32_t sp=c->esp, p=sp-32;
        uint32_t limit=rd32(c->fs_base+8), top=rd32(c->fs_base+4);
        if (sp<40 || sp-40<limit || sp>top || !me2_guest_access(sp-40,40,1) ||
            !me2_guest_write(p,id,sizeof id)) return me2_win_fail(c,998);
        c->esp=p;
        rt_call(c,cb,1,&p);
        c->esp=sp;
    }
    RET(1);
}

static uint32_t g_process_affinity;
static uint32_t g_system_affinity;
static pthread_once_t me2_affinity_once=PTHREAD_ONCE_INIT;
static void me2_init_affinity(void) {
    cpu_set_t set;
    long count=sched_getaffinity(getpid(),sizeof set,&set)==0 ? CPU_COUNT(&set) : sysconf(_SC_NPROCESSORS_ONLN);
    if (count<1) count=1;
    g_system_affinity=count>=32 ? UINT32_MAX : (1u<<count)-1;
}
void me2_capture_system_affinity(void) {
    pthread_once(&me2_affinity_once,me2_init_affinity);
}
static uint32_t me2_system_affinity(void) {
    me2_capture_system_affinity();
    return g_system_affinity;
}
uint32_t me2_process_affinity(void) {
    uint32_t mask=__atomic_load_n(&g_process_affinity,__ATOMIC_RELAXED);
    return mask ? mask : me2_system_affinity();
}
static int me2_self_process(CPU *c) { return ARG(0)==UINT32_MAX; }
static void k_GetProcessAffinityMask(CPU *c) {
    if (!me2_self_process(c)) return me2_win_fail(c,6);
    uint32_t p=ARG(1), s=ARG(2);
    if (!p || !s || me2_spans_overlap(p,4,s,4)) return me2_win_fail(c,87);
    uint32_t all=me2_system_affinity();
    if (!me2_guest_write_pair(p,me2_process_affinity(),s,all))
        return me2_win_fail(c,998);
    RET(1);
}
static void k_SetProcessAffinityMask(CPU *c) {
    if (!me2_self_process(c)) return me2_win_fail(c,6);
    uint32_t mask=ARG(1);
    if (!mask || (mask & ~me2_system_affinity())) return me2_win_fail(c,87);
    __atomic_store_n(&g_process_affinity,mask,__ATOMIC_RELAXED); /* only the guest process */
    RET(1);
}

extern uint64_t me2_vmem_available(void);
static void k_GlobalMemoryStatusEx(CPU *c) {
    uint32_t p=ARG(0);
    if (!me2_guest_span(p,64) || rd32(p)!=64) return me2_win_fail(c,87);
    struct sysinfo info;
    if (sysinfo(&info)) return me2_win_fail(c,31);
    uint64_t total=(uint64_t)info.totalram*info.mem_unit;
    uint64_t avail=((uint64_t)info.freeram+info.bufferram)*info.mem_unit;
    uint64_t page_total=total+(uint64_t)info.totalswap*info.mem_unit;
    uint64_t page_avail=avail+(uint64_t)info.freeswap*info.mem_unit;
    if (avail>total) avail=total;
    if (page_avail>page_total) page_avail=page_total;
    wr32(p+4,total ? (uint32_t)((total-avail)*100/total) : 0);
    wr64(p+8,total); wr64(p+16,avail); wr64(p+24,page_total); wr64(p+32,page_avail);
    wr64(p+40,0x7ffe0000u); wr64(p+48,me2_vmem_available()); wr64(p+56,0);
    RET(1);
}

static void k_Beep(CPU *c) {
    if (ARG(0)<37 || ARG(0)>32767) return me2_win_fail(c,87);
    /* The guest has no tone device; a terminal BEL can't honor Hz or ms. */
    me2_win_fail(c,50);
}
#endif
