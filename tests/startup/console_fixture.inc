/* Test-only guest ABI fixture. Python supplies the real terminal stream. */
#include <sys/wait.h>
#include <unistd.h>
#define C_K(name,...) compat_call("kernel32.dll",name,sizeof((uint32_t[]){__VA_ARGS__})/4,(uint32_t[]){__VA_ARGS__})
#define C_CHECK(expr) do { if (!(expr)) { fprintf(stderr,"console line %d: %s\n",__LINE__,#expr); return 92; } } while (0)
static void console_test_marker(const char *s) { puts(s); fflush(stdout); }
static int console_record(uint32_t p, uint16_t ch) {
    return rd16(p)==1 && rd16(p+2)==0 && rd32(p+4)==1 && rd16(p+8)==1 &&
           rd16(p+14)==ch && rd32(p+16)==0;
}
static int test_console(const char *scenario) {
    rt_init();
    uint32_t h=C_K("GetStdHandle",(uint32_t)-10), out=C_K("GetStdHandle",(uint32_t)-11);
    uint32_t p=ghalloc(256,1), n=p+128;
    if (!strcmp(scenario,"canonical-eof")) {
        C_CHECK(C_K("GetConsoleMode",h,n) && (rd32(n)&2));
        console_test_marker("ready");
        C_CHECK(C_K("ReadConsoleW",h,p,8,n,0) && rd32(n)==3 && rd16(p)=='Q' &&
                rd16(p+2)=='\r' && rd16(p+4)=='\n');
        return 0;
    }
    if (!strcmp(scenario,"job-control")) {
        const char *control=getenv("ME2_CONSOLE_TEST_CONTROL");
        C_CHECK(control && tcgetpgrp(0)==getpgrp());
        pid_t peer=fork();
        if (!peer) { for (;;) pause(); }
        C_CHECK(peer>0);
        sigset_t blocked, previous;
        sigemptyset(&blocked); sigaddset(&blocked,SIGTTOU);
        int masked=!pthread_sigmask(SIG_BLOCK,&blocked,&previous);
        int ok=masked && !setpgid(peer,peer) && C_K("SetConsoleMode",h,0) && !tcsetpgrp(0,peer);
        if (ok) {
            console_test_marker("background");
            char msg;
            ok=read(atoi(control),&msg,1)==1 && msg=='F' && tcgetpgrp(0)==peer;
        }
        if (masked) {
            int restored=!tcsetpgrp(0,getpgrp());
            pthread_sigmask(SIG_SETMASK,&previous,NULL);
            ok=ok && restored;
        }
        kill(peer,SIGKILL); waitpid(peer,NULL,0);
        C_CHECK(ok && tcgetpgrp(0)==getpgrp());
        C_CHECK(C_K("ReadConsoleInputW",h,p,1,n) && rd32(n)==1 && console_record(p,'J'));
        return 0;
    }
    if (!strcmp(scenario,"absent")) {
        C_CHECK(!C_K("GetNumberOfConsoleInputEvents",h,n) && C_K("GetLastError")==6);
        C_CHECK(!C_K("SetConsoleMode",h,0) && C_K("GetLastError")==6);
        C_CHECK(!C_K("ReadConsoleW",h,p,1,n,0) && C_K("GetLastError")==6);
        return 0;
    }
    if (!strcmp(scenario,"closed")) {
        C_CHECK(C_K("SetConsoleMode",h,0));
        console_test_marker("ready");
        C_CHECK(!C_K("ReadConsoleInputW",h,p,1,n) && C_K("GetLastError")==38);
        C_CHECK(C_K("PeekConsoleInputA",h,p,1,n) && rd32(n)==0);
        return 0;
    }
    if (!strcmp(scenario,"drain")) {
        C_CHECK(C_K("SetConsoleMode",h,0));
        console_test_marker("ready");
        C_CHECK(C_K("ReadConsoleInputW",h,p,1,n) && console_record(p,'A'));
        for (unsigned i=0;i<1000;i++) {
            C_CHECK(C_K("GetNumberOfConsoleInputEvents",h,n));
            if (rd32(n)==1) break;
            nanosleep(&(struct timespec){0,1000000},NULL);
        }
        C_CHECK(rd32(n)==1);
        console_test_marker("buffered");
        char msg;
        const char *control=getenv("ME2_CONSOLE_TEST_CONTROL");
        C_CHECK(control && read(atoi(control),&msg,1)==1 && msg=='F');
        C_CHECK(C_K("ReadConsoleW",h,p,1,n,0) && rd32(n)==1 && rd16(p)=='B');
        C_CHECK(!C_K("ReadConsoleInputW",h,p,1,n) && C_K("GetLastError")==38);
        return 0;
    }
    C_CHECK(!strcmp(scenario,"pty"));
    C_CHECK(C_K("SetConsoleMode",h,0));
    C_CHECK(C_K("GetConsoleMode",h,n) && rd32(n)==0);
    C_CHECK(C_K("GetConsoleCP")==437);
    C_CHECK(!C_K("SetConsoleMode",h,4) && C_K("GetLastError")==87);
    C_CHECK(!C_K("SetConsoleMode",h,6) && C_K("GetLastError")==50);
    C_CHECK(!C_K("SetConsoleMode",out,0) && C_K("GetLastError")==6);
    C_CHECK(C_K("GetNumberOfConsoleInputEvents",h,n) && rd32(n)==0);
    wr32(n,0xdeadbeef);
    C_CHECK(!C_K("ReadFile",h,p,1,n,1) && C_K("GetLastError")==87 && rd32(n)==0);
    C_CHECK(C_K("PeekConsoleInputA",h,p,2,n) && rd32(n)==0);
    console_test_marker("records");
    /* A blocking record read must wake on actual terminal input. */
    C_CHECK(C_K("ReadConsoleInputW",h,p,1,n) && rd32(n)==1 && console_record(p,'X'));
    console_test_marker("utf8-tail");
    for (unsigned i=0;i<1000;i++) {
        C_CHECK(C_K("GetNumberOfConsoleInputEvents",h,n));
        if (rd32(n)==5) break;
        nanosleep(&(struct timespec){0,1000000},NULL);
    }
    C_CHECK(rd32(n)==5);
    C_CHECK(!C_K("ReadConsoleInputW",h,p,3,UINT32_MAX-1) && C_K("GetLastError")==998);
    C_CHECK(C_K("PeekConsoleInputA",h,p,3,n) && rd32(n)==3 && console_record(p,0x82) &&
            console_record(p+20,'?') && console_record(p+40,'?'));
    C_CHECK(C_K("GetNumberOfConsoleInputEvents",h,n) && rd32(n)==5);
    C_CHECK(C_K("ReadConsoleInputA",h,p,1,n) && rd32(n)==1 && console_record(p,0x82));
    C_CHECK(C_K("ReadConsoleW",h,p,2,n,0) && rd32(n)==2 && rd16(p)==0xd83d && rd16(p+2)==0xde42);
    C_CHECK(C_K("ReadConsoleA",h,p,1,n,0) && rd32(n)==1 && rd8(p)==0x9c);
    C_CHECK(C_K("ReadFile",h,p,1,n,0) && rd32(n)==1 && rd8(p)=='Z');
    C_CHECK(C_K("GetNumberOfConsoleInputEvents",h,n) && rd32(n)==0);
    C_CHECK(C_K("SetConsoleMode",h,2));
    C_CHECK(C_K("GetConsoleMode",h,n) && rd32(n)==2);
    console_test_marker("line");
    C_CHECK(C_K("ReadConsoleW",h,p,16,n,0) && rd32(n)==4 && rd16(p)=='a' && rd16(p+2)=='b' &&
            rd16(p+4)=='\r' && rd16(p+6)=='\n');
    C_CHECK(C_K("ReadConsoleA",h,p,1,n,0) && rd32(n)==1 && rd8(p)=='C');
    return 0;
}
#undef C_K
#undef C_CHECK
