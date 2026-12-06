/* Exercise the PE32 thunks (including stdcall stack cleanup) using local sockets only. */
static void task3_rx_submit_and_exit(CPU *c) {
    uint32_t p=ARG(0);
    uint32_t r=T3_CALL(c,"ws2_32.dll","WSARecv",rd32(p),rd32(p+4),2,0,rd32(p+8),rd32(p+12),0);
    RET(r==UINT32_MAX && T3_CALL(c,"ws2_32.dll","WSAGetLastError")==997 ? 0 : 1);
    c->esp+=8;
}

static int test_winsock_receives(int staged, const char *path) {
    rt_init();
    const uint32_t bad=UINT32_MAX;
    uint32_t p=ghalloc(1024,1), addr=p+416, peer=p+432, len=p+448, nb=p+452, fl=p+456;
    uint32_t vec=p+464, ov=p+496, a=p+528, b=p+536, events=p+552, ov2=p+560;
    T3_CHECK(T3_WS("WSAStartup",0x202,p)==0);
    uint32_t rx=T3_WS("socket",2,2,17), tx=T3_WS("socket",2,2,17);
    T3_CHECK(rx!=bad && tx!=bad);
    wr16(addr,2); wr32(addr+4,0x0100007f);
    T3_CHECK(T3_WS("bind",rx,addr,16)==0);
    wr32(len,16);
    T3_CHECK(T3_WS("getsockname",rx,addr,len)==0);
    wr32(vec,2); wr32(vec+4,a); wr32(vec+8,4); wr32(vec+12,b);
    wr32(a,0xabababab); wr32(b,0xabababab);
    memcpy(M+p+600,"abcdef",6);
    if (!staged) {
        T3_CHECK(T3_WS("WSARecvFrom",rx,vec,2,nb,fl,peer,0,0,0)==bad && T3_ERR(10014));
        T3_CHECK(T3_WS("WSARecv",rx,vec,0,nb,fl,0,0)==bad && T3_ERR(10022));
        T3_CHECK(T3_WS("WSARecv",rx,vec,2,nb,fl,0,1234)==bad && T3_ERR(10045));
        T3_CHECK(T3_WS("sendto",tx,p+600,6,0,addr,16)==6);
        wr32(fl,2); /* MSG_PEEK is input, not a received flag */
        T3_CHECK(T3_WS("WSARecv",rx,vec,2,nb,fl,0,0)==0 && rd32(nb)==6 && rd32(fl)==0);
        T3_CHECK(!memcmp(M+a,"ab",2) && rd8(a+2)==0xab && !memcmp(M+b,"cdef",4));
        wr32(len,16);
        T3_CHECK(T3_WS("WSARecvFrom",rx,vec,2,nb,fl,peer,len,0,0)==0 && rd32(nb)==6);
        T3_CHECK(rd32(len)==16 && rd16(peer)==2 && rd16(peer+2) && rd32(peer+4)==0x0100007f);
        uint32_t port=rd16(peer+2);
        T3_CHECK(T3_WS("getsockname",tx,peer,len)==0 && rd16(peer+2)==port);
        T3_CHECK(T3_WS("sendto",tx,p+600,6,0,addr,16)==6);
        T3_CHECK(T3_WS("WSARecv",rx,vec,1,nb,fl,0,0)==bad && T3_ERR(10040) && !memcmp(M+a,"ab",2));
    } else {
        uint32_t event=T3_WS("WSACreateEvent"), event2=T3_WS("WSACreateEvent");
        T3_CHECK(event && event2);
        wr32(events,event); wr32(events+4,event2);
        wr32(ov+8,0x12345678); wr32(ov+12,0x87654321); wr32(ov+16,event);
        wr32(ov2+16,event2); wr32(nb,0xfeedface); wr32(len,16);
        T3_CHECK(T3_WS("WSASetEvent",event));
        T3_CHECK(T3_WS("WSARecvFrom",rx,vec,2,nb,fl,peer,len,ov,0)==bad && T3_ERR(997));
        T3_CHECK(rd32(nb)==0xfeedface && rd32(ov)==0x103 && rd32(ov+4)==0);
        T3_CHECK(T3_WS("WSAWaitForMultipleEvents",1,events,0,0,0)==258);
        T3_CHECK(!T3_WS("WSAGetOverlappedResult",rx,ov,nb,0,fl) && T3_ERR(996) && rd32(nb)==0xfeedface);
        T3_CHECK(T3_WS("WSARecv",rx,vec,2,0,fl,ov,0)==bad && T3_ERR(10022));
        wr32(vec+4,p+700); /* provider must already own the WSABUF descriptor snapshot */
        T3_CHECK(T3_WS("sendto",tx,p+600,6,0,addr,16)==6);
        T3_CHECK(T3_WS("WSAWaitForMultipleEvents",1,events,0,2000,0)==0);
        T3_CHECK(!rd32(ov) && rd32(ov+4)==6 && rd32(ov+8)==0x12345678 && rd32(ov+12)==0x87654321 && rd32(ov+16)==event);
        T3_CHECK(!memcmp(M+a,"ab",2) && !memcmp(M+b,"cdef",4) && !rd32(p+700));
        T3_CHECK(rd32(nb)==0xfeedface && rd32(len)==16 && rd16(peer)==2 && rd32(peer+4)==0x0100007f);
        T3_CHECK(T3_WS("WSAGetOverlappedResult",rx,ov,nb,1,fl) && rd32(nb)==6 && !rd32(fl));
        T3_CHECK(!T3_WS("WSAGetOverlappedResult",tx,ov,nb,0,fl) && T3_ERR(10022));
        wr32(vec+4,a); wr32(a,0xabababab);
        /* A data-ready operation completes inline (and clears input-only PEEK). */
        uint32_t ready=p+720, timeout=p+732;
        wr32(ready,1); wr32(ready+4,rx); wr32(timeout,2);
        T3_CHECK(T3_WS("sendto",tx,p+600,6,0,addr,16)==6);
        T3_CHECK(T3_WS("select",0,ready,0,0,timeout)==1);
        wr32(fl,2); wr32(nb,0xfeedface);
        T3_CHECK(T3_WS("WSARecv",rx,vec,2,nb,fl,ov,0)==0 && rd32(nb)==6 && !rd32(fl));
        T3_CHECK(T3_WS("WSAWaitForMultipleEvents",1,events,0,0,0)==0);
        T3_CHECK(T3_WS("WSAResetEvent",event));
        T3_CHECK(T3_WS("WSARecv",rx,vec,1,nb,fl,ov,0)==bad && T3_ERR(10040));
        T3_CHECK(T3_WS("WSAWaitForMultipleEvents",1,events,0,0,0)==258);

        static const FuncEntry funcs[]={{0x00401000,task3_rx_submit_and_exit,0}};
        static Module m={.name="receive-exit-fixture",.base=0x00401000,.size=16,.funcs=funcs,.nfuncs=1};
        T3_CHECK(path && rt_try_load_module(&m,path));
        wr32(p+752,rx); wr32(p+756,vec); wr32(p+760,fl); wr32(p+764,ov);
        uint32_t thread=T3_K("CreateThread",0,0,m.base,p+752,0,0);
        T3_CHECK(thread && T3_K("WaitForSingleObject",thread,2000)==0);
        T3_CHECK(T3_K("GetExitCodeThread",thread,nb) && rd32(nb)==0 && T3_K("CloseHandle",thread));
        T3_CHECK(T3_WS("WSAWaitForMultipleEvents",1,events,0,2000,0)==0);
        T3_CHECK(!T3_WS("WSAGetOverlappedResult",rx,ov,nb,0,fl) && T3_ERR(995));
        T3_CHECK(rd32(ov)==0xc0000120);
        wr32(a,0xabababab);
        T3_CHECK(T3_WS("WSARecv",rx,vec,2,0,fl,ov,0)==bad && T3_ERR(997));
        T3_CHECK(T3_WS("WSARecv",rx,vec,2,0,fl,ov2,0)==bad && T3_ERR(997));
        T3_CHECK(T3_WS("closesocket",rx)==0);
        uint32_t replacement=T3_WS("socket",2,2,17);
        T3_CHECK(replacement!=bad && replacement!=rx);
        wr16(addr+2,0);
        T3_CHECK(T3_WS("bind",replacement,addr,16)==0 && T3_WS("getsockname",replacement,addr,len)==0);
        T3_CHECK(T3_WS("sendto",tx,p+600,6,0,addr,16)==6);
        T3_CHECK(T3_WS("WSAWaitForMultipleEvents",2,events,1,2000,0)==0);
        T3_CHECK(rd32(ov)==0xc0000120 && rd32(ov2)==0xc0000120 && !rd32(ov+4) && rd32(a)==0xabababab);
        T3_CHECK(!T3_WS("WSAGetOverlappedResult",rx,ov,nb,0,fl) && T3_ERR(10038));
        T3_CHECK(!T3_WS("WSAGetOverlappedResult",replacement,ov,nb,0,fl) && T3_ERR(10022));
        T3_CHECK(T3_WS("recv",replacement,p+700,6,0)==6 && !memcmp(M+p+700,"abcdef",6));
        T3_CHECK(T3_WS("WSACloseEvent",event) && T3_WS("WSACloseEvent",event2));
        rx=replacement;
    }
    T3_CHECK(T3_WS("closesocket",rx)==0 && T3_WS("closesocket",tx)==0 && T3_WS("WSACleanup")==0);
    return 0;
}

static void task3_rx_wait_result(CPU *c) {
    uint32_t p=ARG(0);
    task3_watch_wait=1;
    uint32_t r=T3_CALL(c,"ws2_32.dll","WSAGetOverlappedResult",rd32(p),rd32(p+4),p+8,1,p+12);
    task3_watch_wait=0;
    wr32(p+16,1);
    RET(r ? 0 : T3_CALL(c,"ws2_32.dll","WSAGetLastError"));
    c->esp+=8;
}

static int test_winsock_wait_exit(const char *action, const char *path) {
    rt_init();
    const uint32_t bad=UINT32_MAX;
    uint32_t p=ghalloc(1024,1), addr=p+416, vec=p+448, ov=p+464, fl=p+484, event_ptr=p+492;
    uint32_t contents=p+500, args=p+520;
    T3_CHECK(T3_WS("WSAStartup",0x202,p)==0);
    T3_CHECK(T3_WS("WSAStartup",0x202,p)==0); /* non-final cleanup must not cancel */
    uint32_t socket=T3_WS("socket",2,2,17), event=T3_WS("WSACreateEvent");
    T3_CHECK(socket!=bad && event);
    wr16(addr,2); wr32(addr+4,0x0100007f);
    T3_CHECK(T3_WS("bind",socket,addr,16)==0);
    wr32(vec,4); wr32(vec+4,contents); wr32(contents,0xfaceface);
    wr32(event_ptr,event);
    wr32(ov,123);
    T3_CHECK(T3_WS("WSARecv",socket,vec,1,0,fl,ov,0)==bad && T3_ERR(10045) && rd32(ov)==123);
    wr32(ov+16,event); wr32(fl,8);
    T3_CHECK(T3_WS("WSARecv",socket,vec,1,0,fl,ov,0)==bad && T3_ERR(10045) && rd32(ov)==123);
    wr32(fl,0);
    T3_CHECK(T3_WS("WSARecv",socket,vec,1,0,fl,ov,0)==bad && T3_ERR(997));
    T3_CHECK(T3_WS("WSACleanup")==0 && rd32(ov)==0x103);

    static const FuncEntry funcs[]={{0x00401000,task3_rx_wait_result,0}};
    static Module m={.name="receive-wait-fixture",.base=0x00401000,.size=16,.funcs=funcs,.nfuncs=1};
    T3_CHECK(path && rt_try_load_module(&m,path) && !sem_init(&task3_result_entered,0,0));
    wr32(args,socket); wr32(args+4,ov); wr32(args+8,0x1234); wr32(args+12,0x5678);
    uint32_t waiter=T3_K("CreateThread",0,0,m.base,args,0,0);
    T3_CHECK(waiter);
    task3_wait_for_result_waiter();

    int terminating=!strcmp(action,"terminate"), cleanup=!strcmp(action,"cleanup");
    if (terminating) T3_CHECK(T3_K("TerminateThread",waiter,73));
    else if (cleanup) T3_CHECK(T3_WS("WSACleanup")==0);
    else T3_CHECK(T3_WS("closesocket",socket)==0);
    T3_CHECK(T3_K("WaitForSingleObject",waiter,1500)==0);
    T3_CHECK(T3_K("GetExitCodeThread",waiter,p+600) && rd32(p+600)==(terminating ? 73 : 995));
    T3_CHECK(rd32(args+16)==!terminating && rd32(args+8)==0x1234 && rd32(args+12)==0x5678);
    T3_CHECK(rd32(contents)==0xfaceface);
    if (terminating) {
        /* The main thread issued the receive. Killing its waiter must not cancel it. */
        T3_CHECK(rd32(ov)==0x103 && T3_WS("WSAWaitForMultipleEvents",1,event_ptr,0,0,0)==258);
        T3_CHECK(!T3_WS("WSAGetOverlappedResult",socket,ov,args+8,0,args+12) && T3_ERR(996));
        T3_CHECK(T3_WS("closesocket",socket)==0);
    }
    T3_CHECK(rd32(ov)==0xc0000120 && rd32(ov+4)==0);
    T3_CHECK(T3_WS("WSAWaitForMultipleEvents",1,event_ptr,0,0,0)==(cleanup ? 258u : 0u));
    T3_CHECK(T3_K("CloseHandle",waiter) && T3_WS("WSACloseEvent",event));
    if (!cleanup) T3_CHECK(T3_WS("WSACleanup")==0);
    sem_destroy(&task3_result_entered);
    return 0;
}

static int test_winsock_tcp_recvfrom(void) {
    rt_init();
    const uint32_t bad=UINT32_MAX;
    uint32_t p=ghalloc(768,1), addr=p+416, len=p+432, vec=p+440, out=p+456, nb=p+464, fl=p+468;
    uint32_t ov=p+480, event_ptr=p+508;
    T3_CHECK(T3_WS("WSAStartup",0x202,p)==0);
    uint32_t listener=T3_WS("socket",2,1,6), client=T3_WS("socket",2,1,6);
    T3_CHECK(listener!=bad && client!=bad);
    wr16(addr,2); wr32(addr+4,0x0100007f); wr32(len,16);
    T3_CHECK(T3_WS("bind",listener,addr,16)==0 && T3_WS("listen",listener,1)==0);
    T3_CHECK(T3_WS("getsockname",listener,addr,len)==0 && T3_WS("connect",client,addr,16)==0);
    uint32_t rx=T3_WS("accept",listener,0,0);
    T3_CHECK(rx!=bad);
    wr32(vec,1); wr32(vec+4,out);
    wr8(p+600,'X'); wr32(len,0xbad5);
    T3_CHECK(T3_WS("send",client,p+600,1,0)==1);
    T3_CHECK(T3_WS("WSARecvFrom",rx,vec,1,nb,fl,UINT32_MAX,len,0,0)==0 && rd32(nb)==1 && rd8(out)=='X');
    T3_CHECK(rd32(len)==0xbad5);
    uint32_t event=T3_WS("WSACreateEvent");
    T3_CHECK(event);
    wr32(event_ptr,event); wr32(ov+16,event);
    T3_CHECK(T3_WS("WSARecvFrom",rx,vec,1,0,fl,out,UINT32_MAX,ov,0)==bad && T3_ERR(997));
    wr8(p+600,'Y');
    T3_CHECK(T3_WS("send",client,p+600,1,0)==1);
    T3_CHECK(T3_WS("WSAWaitForMultipleEvents",1,event_ptr,0,2000,0)==0);
    T3_CHECK(T3_WS("WSAGetOverlappedResult",rx,ov,nb,1,fl) && rd32(nb)==1 && rd8(out)=='Y');
    T3_CHECK(T3_WS("WSACloseEvent",event) && T3_WS("closesocket",rx)==0 &&
             T3_WS("closesocket",client)==0 && T3_WS("closesocket",listener)==0 && T3_WS("WSACleanup")==0);
    return 0;
}
