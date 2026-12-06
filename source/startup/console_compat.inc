/* Terminal-backed guest console input. Included in adapted hle_win32.c.
 * This is a UTF-8 byte stream, not a host keyboard-event capture. The host
 * retains termios ownership; the console worker never changes stdin flags. */
#include "compat_guest.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <termios.h>

enum { CON_INPUT=0x10a, CON_PROC=1, CON_LINE=2, CON_ECHO=4,
       CON_CAP=4096, CON_RECORD=20 };
static pthread_once_t con_once=PTHREAD_ONCE_INIT;
static pthread_mutex_t con_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t con_changed=PTHREAD_COND_INITIALIZER;
static uint16_t con_queue[CON_CAP];
static unsigned con_head, con_count, con_mode;
static int con_fd=-1, con_canonical, con_controlling, con_error, con_pending_lf;

static uint16_t con_at(unsigned offset) { return con_queue[(con_head+offset)%CON_CAP]; }
static void con_push(uint16_t ch) { con_queue[(con_head+con_count++)%CON_CAP]=ch; }
static void con_enqueue(unsigned scalar) {
    unsigned n=scalar>0xffff ? 2 : 1;
    pthread_mutex_lock(&con_lock);
    while (con_count+n>CON_CAP) pthread_cond_wait(&con_changed,&con_lock);
    if (n==2) {
        scalar-=0x10000;
        con_push(0xd800+(scalar>>10)); con_push(0xdc00+(scalar&1023));
    } else con_push(scalar);
    pthread_cond_broadcast(&con_changed);
    pthread_mutex_unlock(&con_lock);
}

static void *con_produce(void *unused) {
    (void)unused;
    sigset_t stop;
    sigemptyset(&stop); sigaddset(&stop,SIGTTIN);
    /* A foreground console can later become a background job. Don't let
     * a subsequent terminal read stop the entire runner. */
    pthread_sigmask(SIG_BLOCK,&stop,NULL);
    unsigned scalar=0, need=0, min=0;
    int was_cr=0, retried_eio=0, error=38; /* ERROR_HANDLE_EOF after confirmed hangup */
    for (;;) {
        struct pollfd ready={con_fd,POLLIN,0};
        if (poll(&ready,1,-1)<0) { if (errno==EINTR) continue; error=31; break; }
        int hung_up=(ready.revents&POLLHUP)!=0;
        pid_t foreground=con_controlling && !hung_up ? tcgetpgrp(con_fd) : -1;
        if (foreground>=0 && foreground!=getpgrp()) {
            /* POLLIN can stay asserted while another job is foreground. */
            poll(NULL,0,50);
            retried_eio=0;
            continue;
        }
        uint8_t bytes[256];
        ssize_t n=read(con_fd,bytes,sizeof bytes);
        if (n<0 && errno==EINTR) continue;
        if (n<0 && errno==EIO && con_controlling && !hung_up && !retried_eio) {
            /* The terminal can change foreground between tcgetpgrp and read.
             * Retry once with a fresh status; a persistent error is not EOF. */
            retried_eio=1;
            poll(NULL,0,50);
            continue;
        }
        retried_eio=0;
        if (n<0 && (errno==EAGAIN || errno==EWOULDBLOCK) && !(ready.revents&(POLLHUP|POLLERR))) continue;
        if (n==0 && !hung_up && !(ready.revents&POLLERR)) {
            /* The N_TTY line discipline returns zero for an empty VEOF even
             * though the terminal is still open. Wait for more input. */
            poll(NULL,0,50);
            continue;
        }
        if (n<=0) {
            if (!hung_up) error=31;
            break;
        }
        for (ssize_t i=0;i<n;i++) {
            unsigned b=bytes[i];
            if (need) {
                if ((b&0xc0)==0x80) {
                    scalar=(scalar<<6)|(b&63);
                    if (!--need) con_enqueue(scalar>=min && scalar<=0x10ffff &&
                        (scalar<0xd800 || scalar>0xdfff) ? scalar : 0xfffd);
                    continue;
                }
                need=0; con_enqueue(0xfffd);
            }
            if (b<128) {
                if (!(b=='\n' && was_cr)) con_enqueue(b=='\n' ? '\r' : b);
                was_cr=b=='\r';
            } else {
                was_cr=0;
                if (b>=0xc2 && b<=0xdf) { scalar=b&31; need=1; min=0x80; }
                else if (b>=0xe0 && b<=0xef) { scalar=b&15; need=2; min=0x800; }
                else if (b>=0xf0 && b<=0xf4) { scalar=b&7; need=3; min=0x10000; }
                else con_enqueue(0xfffd);
            }
        }
    }
    if (need) con_enqueue(0xfffd);
    close(con_fd);
    pthread_mutex_lock(&con_lock);
    con_error=error;
    pthread_cond_broadcast(&con_changed);
    pthread_mutex_unlock(&con_lock);
    return NULL;
}

static void con_init(void) {
    struct termios mode;
    struct stat input, opened;
    if (tcgetattr(STDIN_FILENO,&mode) || fstat(STDIN_FILENO,&input)) return;
    pid_t fg=tcgetpgrp(STDIN_FILENO);
    if (fg>=0 && fg!=getpgrp()) return; /* never read another job's terminal */
    int fd=open("/proc/self/fd/0",O_RDONLY|O_NOCTTY|O_CLOEXEC|O_NONBLOCK);
    if (fd<0) return;
    if (fstat(fd,&opened) || opened.st_dev!=input.st_dev || opened.st_ino!=input.st_ino ||
        !isatty(fd)) { close(fd); return; }
    con_canonical=(mode.c_lflag&ICANON)!=0;
    con_controlling=fg>=0;
    con_mode=(con_canonical ? CON_LINE : 0) | (mode.c_lflag&ISIG ? CON_PROC : 0) |
             (mode.c_lflag&ECHO ? CON_ECHO : 0);
    pthread_attr_t attr;
    if (pthread_attr_init(&attr)) { close(fd); return; }
    con_fd=fd;
    pthread_t thread;
    if (pthread_attr_setdetachstate(&attr,PTHREAD_CREATE_DETACHED) || pthread_create(&thread,&attr,con_produce,NULL)) {
        close(fd); con_fd=-1;
    }
    pthread_attr_destroy(&attr);
}
static int con_attached(uint32_t h) {
    if (h!=CON_INPUT) return 0;
    pthread_once(&con_once,con_init);
    return con_fd>=0; /* on hangup, retain the input object and its buffered data */
}

/* CP437 high half; control bytes and ASCII map directly. */
static uint8_t con_ansi(uint16_t ch) {
    static const uint16_t high[]={
        0x00c7,0x00fc,0x00e9,0x00e2,0x00e4,0x00e0,0x00e5,0x00e7,0x00ea,0x00eb,0x00e8,0x00ef,0x00ee,0x00ec,0x00c4,0x00c5,
        0x00c9,0x00e6,0x00c6,0x00f4,0x00f6,0x00f2,0x00fb,0x00f9,0x00ff,0x00d6,0x00dc,0x00a2,0x00a3,0x00a5,0x20a7,0x0192,
        0x00e1,0x00ed,0x00f3,0x00fa,0x00f1,0x00d1,0x00aa,0x00ba,0x00bf,0x2310,0x00ac,0x00bd,0x00bc,0x00a1,0x00ab,0x00bb,
        0x2591,0x2592,0x2593,0x2502,0x2524,0x2561,0x2562,0x2556,0x2555,0x2563,0x2551,0x2557,0x255d,0x255c,0x255b,0x2510,
        0x2514,0x2534,0x252c,0x251c,0x2500,0x253c,0x255e,0x255f,0x255a,0x2554,0x2569,0x2566,0x2560,0x2550,0x256c,0x2567,
        0x2568,0x2564,0x2565,0x2559,0x2558,0x2552,0x2553,0x256b,0x256a,0x2518,0x250c,0x2588,0x2584,0x258c,0x2590,0x2580,
        0x03b1,0x00df,0x0393,0x03c0,0x03a3,0x03c3,0x00b5,0x03c4,0x03a6,0x0398,0x03a9,0x03b4,0x221e,0x03c6,0x03b5,0x2229,
        0x2261,0x00b1,0x2265,0x2264,0x2320,0x2321,0x00f7,0x2248,0x00b0,0x2219,0x00b7,0x221a,0x207f,0x00b2,0x25a0,0x00a0
    };
    if (ch<128) return ch;
    for (unsigned i=0;i<sizeof high/sizeof *high;i++) if (high[i]==ch) return 128+i;
    return '?';
}

/* Explicit PE32 INPUT_RECORD: WORD type, padding, KEY_EVENT_RECORD union. */
static void con_record(uint8_t dst[CON_RECORD], uint16_t ch, int wide) {
    memset(dst,0,CON_RECORD);
    dst[0]=1; dst[4]=1; dst[8]=1; /* KEY_EVENT, bKeyDown, wRepeatCount */
    if (ch=='\r' || ch=='\t' || ch=='\b' || ch==27) dst[10]=(uint8_t)ch;
    dst[14]=wide ? (uint8_t)ch : con_ansi(ch);
    dst[15]=wide ? ch>>8 : 0;
}

static void con_query(CPU *c, int query_mode) {
    if (!con_attached(ARG(0))) return me2_win_fail(c,6);
    pthread_mutex_lock(&con_lock);
    uint32_t value=query_mode ? con_mode : con_count;
    pthread_mutex_unlock(&con_lock);
    if (!me2_guest_write(ARG(1),&value,4)) return me2_win_fail(c,998);
    RET(1);
}
static void k_GetConsoleMode(CPU *c) { con_query(c,1); }
static void k_GetNumberOfConsoleInputEvents(CPU *c) { con_query(c,0); }

static void k_SetConsoleMode(CPU *c) {
    if (!con_attached(ARG(0))) return me2_win_fail(c,6);
    uint32_t mode=ARG(1), error=0;
    pthread_mutex_lock(&con_lock);
    if (mode&~(CON_PROC|CON_LINE|CON_ECHO)) error=50;
    else if ((mode&CON_ECHO) && !(mode&CON_LINE)) error=87;
    else if (((mode^con_mode)&(CON_PROC|CON_ECHO)) || (con_canonical && !(mode&CON_LINE))) error=50;
    else { con_mode=mode; pthread_cond_broadcast(&con_changed); }
    pthread_mutex_unlock(&con_lock);
    if (error) return me2_win_fail(c,error);
    RET(1);
}

/* A requested line is ready at CR, EOF, or when queue backpressure is
 * reached. Free one slot before a surrogate-pair producer can deadlock. */
static unsigned con_char_ready(void) {
    if (!(con_mode&CON_LINE) || con_pending_lf) return con_count;
    for (unsigned i=0;i<con_count;i++) if (con_at(i)=='\r') return i+1;
    return con_error || con_count>=CON_CAP-1 ? con_count : 0;
}

static void con_read(CPU *c, int record, int wide, int peek) {
    if (!con_attached(ARG(0))) return me2_win_fail(c,6);
    uint32_t p=ARG(1), limit=ARG(2), out=ARG(3);
    unsigned width=record ? CON_RECORD : wide ? 2 : 1;
    uint64_t span=(uint64_t)limit*width;
    if ((!record && ARG(4)) || me2_spans_overlap(p,span,out,4)) return me2_win_fail(c,87);
    if (!me2_guest_access(out,4,1) || (limit && (!me2_guest_span(p,span) || !me2_guest_access(p,span,1))))
        return me2_win_fail(c,998);
    pthread_mutex_lock(&con_lock);
    unsigned available=0;
    while (limit) {
        available=record ? con_count : con_char_ready();
        if (available || (!record && con_pending_lf) || peek || con_error) break;
        pthread_cond_wait(&con_changed,&con_lock);
    }
    uint32_t error=limit && !available && !peek && (record || !con_pending_lf) ? con_error : 0;
    uint32_t count=0, used=0;
    int pending=con_pending_lf;
    uint8_t data[CON_CAP*CON_RECORD];
    if (!error && record) {
        count=used=available<limit ? available : limit;
        for (unsigned i=0;i<count;i++) con_record(data+i*CON_RECORD,con_at(i),wide);
    } else if (!error) while (count<limit && (pending || used<available)) {
        uint16_t ch;
        int end=0;
        if (pending) { ch='\n'; pending=0; end=1; }
        else {
            ch=con_at(used++);
            if (ch=='\r' && (con_mode&CON_LINE)) pending=1;
            if (!wide && ch>=0xd800 && ch<=0xdbff && used<available &&
                con_at(used)>=0xdc00 && con_at(used)<=0xdfff) used++;
        }
        data[count*width]=wide ? (uint8_t)ch : con_ansi(ch);
        if (wide) data[count*width+1]=ch>>8;
        count++;
        if (end) break;
    }
    if ((count && !me2_guest_write(p,data,(size_t)count*width)) || !me2_guest_write(out,&count,4)) error=998;
    if (!error && !peek) {
        con_head=(con_head+used)%CON_CAP; con_count-=used;
        if (!record) con_pending_lf=pending;
        pthread_cond_broadcast(&con_changed);
    }
    pthread_mutex_unlock(&con_lock);
    if (error) return me2_win_fail(c,error);
    RET(1);
}
static void k_PeekConsoleInputA(CPU *c) { con_read(c,1,0,1); }
static void k_ReadConsoleInputA(CPU *c) { con_read(c,1,0,0); }
static void k_ReadConsoleInputW(CPU *c) { con_read(c,1,1,0); }
static void k_ReadConsoleA(CPU *c) { con_read(c,0,0,0); }
static void k_ReadConsoleW(CPU *c) { con_read(c,0,1,0); }
int me2_read_console_file(CPU *c) {
    if (!con_attached(ARG(0))) return 0;
    uint32_t out=ARG(3), zero=0;
    k_ReadConsoleA(c);
    if (!c->eax) me2_guest_write(out,&zero,4); /* synchronous ReadFile initializes the valid count on failure */
    return 1;
}
