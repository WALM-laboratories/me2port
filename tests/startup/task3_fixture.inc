#define T3_CALL(c,d,n,...) task3_call(c,d,n,sizeof((uint32_t[]){__VA_ARGS__})/4,(uint32_t[]){__VA_ARGS__})
#define T3_K(n,...) T3_CALL(&g_cpu,"kernel32.dll",n,__VA_ARGS__)
#define T3_U(n,...) T3_CALL(&g_cpu,"user32.dll",n,__VA_ARGS__)
#define T3_I(n,...) T3_CALL(&g_cpu,"imm32.dll",n,__VA_ARGS__)
#define T3_CHECK(expr) do { if (!(expr)) { fprintf(stderr,"task 3 fixture line %d: %s\n",__LINE__,#expr); return 92; } } while (0)

static uint32_t task3_call(CPU *c, const char *dll, const char *name, int n, const uint32_t *args) {
    uint32_t addr=hle_resolve_impl(dll,name), sp=c->esp;
    if (!addr) { fprintf(stderr,"missing HLE %s!%s\n",dll,name); exit(90); }
    for (int i=n-1;i>=0;i--) push32(c,args[i]);
    push32(c,0xfffffff0u);
    hle_invoke(c,addr);
    if (c->esp!=sp) { fprintf(stderr,"wrong stack cleanup for %s!%s\n",dll,name); exit(91); }
    return c->eax;
}

static void task3_message_thread(CPU *c) {
    uint32_t p=ARG(0), result=0;
    if (T3_CALL(c,"ws2_32.dll","#111") != 0) { RET(2); c->esp+=8; return; }
    T3_CALL(c,"wsock32.dll","WSASetLastError",4567);
    if (T3_CALL(c,"ws2_32.dll","#111") != 4567) { RET(3); c->esp+=8; return; }
    uint32_t parent_window=rd32(p+96), parent_imc=rd32(p+100);
    uint32_t own_imc=T3_CALL(c,"imm32.dll","ImmCreateContext");
    if (!own_imc || T3_CALL(c,"imm32.dll","ImmGetContext",parent_window) ||
        T3_CALL(c,"imm32.dll","ImmDestroyContext",parent_imc) ||
        T3_CALL(c,"imm32.dll","ImmGetCompositionStringW",parent_imc,8,0,0)!=(uint32_t)-2 ||
        T3_CALL(c,"imm32.dll","ImmAssociateContext",parent_window,own_imc) ||
        T3_CALL(c,"kernel32.dll","GetLastError")!=5 ||
        !T3_CALL(c,"imm32.dll","ImmDestroyContext",own_imc)) { RET(4); c->esp+=8; return; }
    if (T3_CALL(c,"user32.dll","PeekMessageW",p,UINT32_MAX,0,0,1) &&
        !rd32(p) && rd32(p+4)==0x8042 && rd32(p+8)==123 && rd32(p+12)==456)
        result=1;
    RET(result); c->esp+=8;
}

static int test_window_and_ime_compat(const char *path) {
    rt_init();
    uint32_t p=ghalloc(128,1), title=hle_wstr("Original"), klass=hle_wstr("Fixture");
    uint32_t a=T3_U("CreateWindowExW",0,klass,title,0,0,0,320,200,0,0,0,0);
    uint32_t b=T3_U("CreateWindowExW",0,klass,title,0,0,0,320,200,0,0,0,0);
    T3_CHECK(a && b && a!=b);
    wr8(p+64,0x80); wr8(p+65,0xe9);
    T3_CHECK(T3_U("SetWindowTextA",a,p+64));
    T3_CHECK(T3_U("GetWindowTextW",a,p,32)==2 && rd16(p)==0x20ac && rd16(p+2)==0xe9 && !rd16(p+4));
    T3_CHECK(T3_U("GetWindowTextW",b,p,32)==8 && rd16(p)=='O');
    T3_CHECK(!T3_U("SetWindowTextA",0,p+64) && T3_K("GetLastError")==1400);
    T3_CHECK(T3_U("SetWindowTextA",a,0) && !T3_U("GetWindowTextW",a,p,32) && !rd16(p));

    wr8(UINT32_MAX-1,'Z'); wr8(UINT32_MAX,0);
    T3_CHECK(T3_U("SetWindowTextA",a,UINT32_MAX-1));
    T3_CHECK(T3_U("GetWindowTextW",a,p,32)==1 && rd16(p)=='Z');
    wr8(UINT32_MAX,'Q');
    T3_CHECK(!T3_U("SetWindowTextA",a,UINT32_MAX) && T3_K("GetLastError")==998);
    T3_CHECK(T3_U("GetWindowTextW",a,p,32)==1 && rd16(p)=='Z');

    uint32_t arrow=T3_U("LoadCursorA",0,32512);
    T3_CHECK(arrow && arrow==T3_U("LoadCursorW",0,32512) && !T3_U("LoadCursorA",0,12));
    T3_U("SetCursor",arrow);
    T3_CHECK(T3_U("SetCursorPos",40,60));
    wr32(p,24); T3_CHECK(!T3_U("GetCursorInfo",p));
    wr32(p,20); wr32(p+20,0xdeadbeef);
    T3_CHECK(T3_U("GetCursorInfo",p) && rd32(p+4)==1 && rd32(p+8)==arrow &&
             rd32(p+12)==40 && rd32(p+16)==60 && rd32(p+20)==0xdeadbeef);
    T3_U("ShowCursor",0);
    T3_CHECK(T3_U("GetCursorInfo",p) && !rd32(p+4) && rd32(p+8)==arrow);

    uint32_t one=T3_I("ImmCreateContext"), two=T3_I("ImmCreateContext");
    T3_CHECK(one && two && one!=two);
    T3_CHECK(!T3_I("ImmAssociateContext",a,one) && T3_I("ImmAssociateContext",a,two)==one);
    wr32(p+96,a); wr32(p+100,two);

    static const FuncEntry funcs[]={{0x00401000,task3_message_thread,0}};
    static Module m={.name="message-fixture",.base=0x00401000,.size=16,.funcs=funcs,.nfuncs=1};
    T3_CHECK(path && rt_try_load_module(&m,path));
    uint32_t thread=T3_K("CreateThread",0,0,m.base,p,4,p+64), tid=rd32(p+64);
    T3_CHECK(thread && tid);
    T3_U("ShowWindow",a,1);
    T3_CALL(&g_cpu,"ws2_32.dll","#112",5678);
    T3_CHECK(T3_U("PostThreadMessageW",tid,0x8042,123,456));
    T3_CHECK(!T3_U("PeekMessageW",p,0,0,0,1));
    for (unsigned j=1; j<256; ++j) T3_CHECK(T3_U("PostThreadMessageW",tid,0x8043,j,0));
    T3_CHECK(!T3_U("PostThreadMessageW",tid,0x8044,0,0) && T3_K("GetLastError")==1816);
    hle_ui_char('X'); /* frontend pressure must not evict already accepted thread posts */
    T3_CALL(&g_cpu,"ws2_32.dll","#112",5678);
    T3_CHECK(T3_K("ResumeThread",thread)==1 && T3_K("WaitForSingleObject",thread,2000)==0);
    T3_CHECK(T3_K("GetExitCodeThread",thread,p+64) && rd32(p+64)==1);
    T3_CHECK(T3_CALL(&g_cpu,"ws2_32.dll","#111")==5678);
    T3_CHECK(!T3_U("PostThreadMessageW",tid,0x8042,0,0) && T3_K("GetLastError")==1444);
    T3_CHECK(!T3_U("PostThreadMessageW",0,0x8042,0,0) && T3_K("GetLastError")==1444);
    T3_CHECK(T3_K("CloseHandle",thread));

    T3_CHECK(T3_I("ImmGetContext",a)==two && !T3_I("ImmGetContext",b));
    T3_CHECK(!T3_I("ImmReleaseContext",b,two) && T3_I("ImmReleaseContext",a,two) && !T3_I("ImmReleaseContext",a,two));
    wr32(p,0xc0ffee);
    T3_CHECK(T3_I("ImmGetCompositionStringW",two,8,p,32)==(uint32_t)-1 && rd32(p)==0xc0ffee);
    T3_CHECK(T3_I("ImmDestroyContext",two) && !T3_I("ImmGetContext",a) && !T3_I("ImmDestroyContext",two));
    T3_CHECK(T3_I("ImmGetCompositionStringW",two,8,p,32)==(uint32_t)-2);
    T3_CHECK(!T3_I("ImmAssociateContext",a,two) && !T3_I("ImmGetContext",a));
    T3_CHECK(T3_I("ImmDestroyContext",one));
    return 0;
}

#define T3_WS(n,...) T3_CALL(&g_cpu,"ws2_32.dll",n,__VA_ARGS__)
#define T3_W1(n,...) T3_CALL(&g_cpu,"wsock32.dll",n,__VA_ARGS__)
#define T3_ERR(n) (T3_WS("#111")==n && T3_W1("WSAGetLastError")==n)

static int64_t task3_clock_ns(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC,&now)) abort();
    return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

static void task3_receive_thread(CPU *c) {
    uint32_t p=ARG(0);
    RET(T3_CALL(c,"ws2_32.dll","recv",rd32(p),p+4,4,0));
    c->esp+=8;
}

static int test_winsock_loopback(const char *path) {
    rt_init();
    const uint32_t bad=UINT32_MAX;
    uint32_t p=ghalloc(1024,1), addr=p+416, len=p+440, out=p+448, io=p+480, fds=p+512, tv=p+776;
    T3_CHECK(T3_WS("#115",0x202,p)==0);
    T3_CHECK(rd16(p)==0x202 && rd16(p+2)==0x202 && rd8(p+4) && rd32(p+396)==0);
    T3_CHECK(T3_W1("WSAStartup",0x101,p)==0 && rd16(p)==0x101);
    T3_CHECK(T3_WS("#116")==0);
    T3_CHECK(T3_WS("#8",0x01020304)==0x04030201 && T3_WS("#14",0x04030201)==0x01020304);
    T3_CHECK(T3_WS("#9",0x1122)==0x2211 && T3_WS("#15",0x2211)==0x1122);
    uint32_t ip=T3_WS("#10",gstrdup("127.0.0.1"));
    T3_CHECK(ip==0x0100007f && T3_W1("inet_addr",gstrdup("invalid"))==bad);
    uint32_t str=T3_WS("#11",ip);
    T3_CHECK(str && !strcmp(GSTR(str),"127.0.0.1"));
    uint32_t he=T3_WS("#52",gstrdup("127.0.0.1"));
    T3_CHECK(he && rd16(he+8)==2 && rd16(he+10)==4 && rd32(rd32(rd32(he+12)))==ip);
    T3_CHECK(!strcmp(GSTR(rd32(he)),"fixture-loopback"));
    T3_CHECK(!strcmp(GSTR(rd32(rd32(he+4))),"fixture-alias") && !rd32(rd32(he+4)+4));
    T3_CHECK(!rd32(rd32(he+12)+4));
    wr32(addr,ip);
    he=T3_WS("#51",addr,4,2);
    T3_CHECK(he && rd32(rd32(rd32(he+12)))==ip && !strcmp(GSTR(rd32(he)),"fixture-loopback"));
    T3_CHECK(!T3_WS("#51",addr,3,2) && T3_ERR(10014));
    T3_CHECK(T3_WS("#57",p,256)==0 && rd8(p));
    T3_CHECK(T3_W1("#22",1234,2)==bad && T3_ERR(10038));

    wr16(addr,2); wr16(addr+2,0); wr32(addr+4,ip);
    uint32_t listener=T3_W1("#23",2,1,6);
    T3_CHECK(listener!=bad);
    wr32(io,1); wr32(len,4);
    T3_CHECK(T3_WS("#21",listener,0xffff,4,io,4)==0);
    T3_CHECK(T3_WS("#7",listener,0xffff,4,out,len)==0 && rd32(out)==1 && rd32(len)==4);
    T3_CHECK(T3_WS("#2",listener,addr,16)==0 && T3_WS("#13",listener,2)==0);
    wr32(len,16);
    T3_CHECK(T3_WS("#6",listener,addr,len)==0 && rd32(len)==16 && rd16(addr)==2 && rd16(addr+2));
    uint32_t client=T3_WS("socket",2,1,6);
    T3_CHECK(client!=bad && client!=listener && T3_W1("#4",client,addr,16)==0);
    wr32(len,16);
    T3_CHECK(T3_W1("#5",client,out,len)==0 && rd32(len)==16 && rd16(out+2)==rd16(addr+2));
    wr32(len,16);
    uint32_t peer=T3_WS("#1",listener,out,len);
    T3_CHECK(peer!=bad && rd32(len)==16 && rd32(out+4)==ip);
    memcpy(M+io,"ping",4);
    T3_CHECK(T3_WS("#19",client,io,4,0)==4);
    wr32(fds,1); wr32(fds+4,peer); wr32(tv,1);
    T3_CHECK(T3_WS("#18",0,fds,0,0,tv)==1 && rd32(fds)==1 && rd32(fds+4)==peer);
    T3_CHECK(T3_WS("WSAIoctl",peer,0x4004667f,0,0,out,4,len,0,0)==0 && rd32(out)==4 && rd32(len)==4);
    T3_CHECK(T3_W1("recv",peer,out,4,0)==4 && !memcmp(M+out,"ping",4));
    T3_CHECK(T3_W1("send",peer,out,4,0)==4 && T3_WS("recv",client,out,4,0)==4 && !memcmp(M+out,"ping",4));
    T3_CHECK(T3_W1("#22",peer,1)==0 && T3_WS("recv",client,out,1,0)==0);
    T3_CHECK(T3_WS("#3",peer)==0 && T3_WS("closesocket",client)==0);

    /* Close from the main guest thread after the receive has acquired its
     * private fd. Hold the receive at entry to the real Linux recvmsg. */
    static const FuncEntry funcs[]={{0x00401000,task3_receive_thread,0}};
    static Module m={.name="receive-fixture",.base=0x00401000,.size=16,.funcs=funcs,.nfuncs=1};
    T3_CHECK(path && rt_try_load_module(&m,path));
    uint32_t closer=T3_WS("socket",2,1,6);
    T3_CHECK(closer!=bad && T3_W1("#4",closer,addr,16)==0);
    uint32_t blocked=T3_WS("#1",listener,0,0);
    T3_CHECK(blocked!=bad);
    wr32(io,blocked); wr32(io+4,0xdeadbeef);
    task3_recv_gate(io+4,0); /* arm with the exact guest receive-buffer address */
    uint32_t thread=T3_K("CreateThread",0,0,m.base,io,0,0);
    T3_CHECK(thread);
    task3_recv_gate_wait();
    T3_CHECK(T3_WS("closesocket",blocked)==0);
    uint32_t replacement=T3_WS("socket",2,2,17);
    T3_CHECK(replacement!=bad && replacement!=blocked);
    T3_CHECK(T3_WS("recv",blocked,out,4,0)==bad && T3_ERR(10038));
    task3_recv_gate(0,1);
    T3_CHECK(T3_K("WaitForSingleObject",thread,2000)==0);
    T3_CHECK(T3_K("GetExitCodeThread",thread,len) && rd32(len)==0 && rd32(io+4)==0xdeadbeef);
    T3_CHECK(T3_K("CloseHandle",thread) && T3_WS("closesocket",replacement)==0);
    T3_CHECK(T3_WS("closesocket",closer)==0 && T3_W1("#3",listener)==0);
    T3_CHECK(T3_WS("#3",client)==bad && T3_ERR(10038));

    uint32_t u=T3_WS("socket",2,2,17), v=T3_W1("#23",2,2,17);
    T3_CHECK(u!=bad && v!=bad && u!=v && u!=client && v!=client);
    wr16(addr+2,0); wr32(len,16);
    T3_CHECK(T3_WS("bind",u,addr,16)==0 && T3_WS("getsockname",u,addr,len)==0);
    wr32(fds,65); wr32(fds+4,u);
    T3_CHECK(T3_WS("select",0,fds,0,0,tv)==bad && T3_ERR(10014) && rd32(fds)==65);
    wr32(UINT32_MAX-3,1);
    T3_CHECK(T3_WS("select",0,UINT32_MAX-3,0,0,tv)==bad && T3_ERR(10014) && rd32(UINT32_MAX-3)==1);
    wr32(fds,1); wr32(tv,0); wr32(tv+4,20000);
    T3_WS("#112",5678);
    int64_t began=task3_clock_ns();
    T3_CHECK(T3_WS("select",0,fds,0,0,tv)==0 && rd32(fds)==0 && rd32(tv+4)==20000 && T3_ERR(5678));
    T3_CHECK(task3_clock_ns()-began>=20000000);
    wr32(tv,1); wr32(tv+4,0);

    /* No input and still blocking: Linux EAGAIN from SO_RCVTIMEO must not be WSAEWOULDBLOCK. */
    wr32(io,30);
    T3_CHECK(T3_WS("#21",u,0xffff,0x1006,io,4)==0);
    wr32(out,0xaabbccdd);
    began=task3_clock_ns();
    T3_CHECK(T3_WS("recv",u,out,4,0)==bad);
    T3_CHECK(T3_ERR(10060) && rd32(out)==0xaabbccdd);
    T3_CHECK(task3_clock_ns()-began>=30000000);
    wr32(io,1);
    T3_CHECK(T3_W1("#12",u,0x8004667e,io)==0);
    T3_CHECK(T3_WS("recv",u,out,4,0)==bad && T3_ERR(10035));
    memcpy(M+io,"pong",4);
    T3_CHECK(T3_WS("#20",v,io,4,0,addr,16)==4);
    wr32(fds,1); wr32(fds+4,u);
    T3_CHECK(T3_WS("select",0,fds,0,0,tv)==1);
    wr32(len,16);
    T3_CHECK(T3_WS("#17",u,io,4,0,out,len)==4 && rd32(len)==16 && !memcmp(M+io,"pong",4));
    T3_CHECK(T3_W1("sendto",u,io,4,0,out,16)==4);
    T3_CHECK(T3_WS("recvfrom",v,io+8,4,0,0,0)==4 && !memcmp(M+io+8,"pong",4));
    T3_CHECK(T3_WS("WSAIoctl",u,0xc8000006,0,0,0,0,len,0,0)==bad && T3_ERR(10045));
    T3_CHECK(T3_W1("WSACleanup")==0);
    T3_CHECK(T3_WS("#23",2,1,6)==bad && T3_ERR(10093));
    T3_CHECK(T3_WS("WSAStartup",0x202,p)==0);
    T3_CHECK(T3_WS("#3",u)==bad && T3_ERR(10038));
    T3_CHECK(T3_WS("#116")==0);
    return 0;
}
