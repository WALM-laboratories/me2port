/* IPv4 Winsock 1/2 synchronous calls. Never hand a Linux fd to the guest.
 * Blocking calls hold a private fd reference, not the table or global HLE lock. */
#include "compat_guest.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

#define WS_MAX 256
static struct { uint32_t handle; int fd; } ws_slots[WS_MAX];
static pthread_mutex_t ws_mx = PTHREAD_MUTEX_INITIALIZER;
static uint32_t ws_next = 0x51000000;
static unsigned ws_starts;
static uint64_t ws_epoch;
static _Thread_local uint32_t ws_hostent, ws_ntoa;

static unsigned ws_errno(int error) {
    switch (error) {
    case EINTR: return 10004;
    case EACCES: case EPERM: return 10013;
    case EFAULT: return 10014;
    case EINVAL: return 10022;
    case EMFILE: case ENFILE: return 10024;
    case EAGAIN: return 10035;
    case EINPROGRESS: return 10036;
    case EALREADY: return 10037;
    case EBADF: case ENOTSOCK: return 10038;
    case EDESTADDRREQ: return 10039;
    case EMSGSIZE: return 10040;
    case EPROTOTYPE: return 10041;
    case ENOPROTOOPT: return 10042;
    case EPROTONOSUPPORT: return 10043;
    case ESOCKTNOSUPPORT: return 10044;
    case EOPNOTSUPP: return 10045;
    case EAFNOSUPPORT: return 10047;
    case EADDRINUSE: return 10048;
    case EADDRNOTAVAIL: return 10049;
    case ENETDOWN: return 10050;
    case ENETUNREACH: return 10051;
    case ENETRESET: return 10052;
    case ECONNABORTED: return 10053;
    case ECONNRESET: return 10054;
    case ENOMEM: case ENOBUFS: return 10055;
    case EISCONN: return 10056;
    case ENOTCONN: return 10057;
    case EPIPE: case ESHUTDOWN: return 10058;
    case ETIMEDOUT: return 10060;
    case ECONNREFUSED: return 10061;
    case EHOSTUNREACH: return 10065;
    default: return 10022;
    }
}
static void ws_fail(CPU* c, unsigned error) { hle_set_last_error(c, error); RET(UINT32_MAX); }
static int ws_started(CPU* c) {
    pthread_mutex_lock(&ws_mx);
    int ok = ws_starts != 0;
    pthread_mutex_unlock(&ws_mx);
    if (!ok) ws_fail(c, 10093);
    return ok;
}
static int ws_find(uint32_t h) { /* ws_mx held */
    for (int i = 0; h && i < WS_MAX; ++i) if (ws_slots[i].handle == h) return i;
    return -1;
}
static int ws_fd(CPU* c, uint32_t h, uint64_t* epoch) {
    pthread_mutex_lock(&ws_mx);
    int i = ws_find(h), fd = -1;
    unsigned error = !ws_starts ? 10093 : 10038;
    if (i >= 0) {
        fd = fcntl(ws_slots[i].fd, F_DUPFD_CLOEXEC, 0);
        if (fd < 0) error = ws_errno(errno);
        else if (epoch) *epoch = ws_epoch;
    }
    pthread_mutex_unlock(&ws_mx);
    if (fd < 0) ws_fail(c, error);
    return fd;
}
static uint32_t ws_adopt(CPU* c, int fd, uint64_t epoch) {
    if (fd < 0) { ws_fail(c, ws_errno(errno)); return UINT32_MAX; }
    pthread_mutex_lock(&ws_mx);
    unsigned error = 10024;
    if (!ws_starts || ws_epoch != epoch) error = 10093;
    else for (int i = 0; i < WS_MAX; ++i) {
        if (!ws_slots[i].handle && ws_next < 0x51ffffff) {
            uint32_t h = ws_slots[i].handle = ++ws_next;
            ws_slots[i].fd = fd;
            pthread_mutex_unlock(&ws_mx);
            RET(h); return h;
        }
    }
    pthread_mutex_unlock(&ws_mx);
    close(fd); ws_fail(c, error); return UINT32_MAX;
}
static void ws_result(CPU* c, int fd, int result) {
    int error = errno;
    close(fd);
    if (result < 0) ws_fail(c, ws_errno(error)); else RET(result);
}
static void rx_close(uint32_t socket, int signal_event);
static void ws_close_slot(int i, int signal_event) { /* ws_mx held */
    rx_close(ws_slots[i].handle, signal_event);
    shutdown(ws_slots[i].fd, SHUT_RDWR);
    close(ws_slots[i].fd);
    ws_slots[i].handle = 0;
}
static void rx_exit_thread(uint32_t tid);
void me2_winsock_drop_thread(uint32_t tid) {
    rx_exit_thread(tid);
    if (ws_hostent) ghfree(ws_hostent);
    if (ws_ntoa) ghfree(ws_ntoa);
    ws_hostent = ws_ntoa = 0;
}
static void ws_WSAStartup(CPU* c) {
    unsigned major = ARG(0) & 255, minor = (ARG(0) >> 8) & 255;
    if (major < 1 || major > 2) { RET(10092); return; }
    uint32_t p = ARG(1);
    if (!me2_guest_span(p, 400)) { RET(10014); return; }
    unsigned max_minor = major == 2 ? 2 : 1;
    if (minor > max_minor) minor = max_minor;
    memset(M + p, 0, 400);
    wr16(p, major | (minor << 8)); wr16(p + 2, 0x202);
    memcpy(M + p + 4, "WinSock 2.2", sizeof "WinSock 2.2");
    memcpy(M + p + 261, "Running", sizeof "Running");
    if (major == 1) { wr16(p + 390, WS_MAX); wr16(p + 392, 65467); }
    pthread_mutex_lock(&ws_mx); ++ws_starts; pthread_mutex_unlock(&ws_mx);
    RET(0);
}
static void ws_WSACleanup(CPU* c) {
    pthread_mutex_lock(&ws_mx);
    if (!ws_starts) { pthread_mutex_unlock(&ws_mx); ws_fail(c, 10093); return; }
    if (!--ws_starts) {
        ++ws_epoch;
        for (int i = 0; i < WS_MAX; ++i) if (ws_slots[i].handle) ws_close_slot(i, 0);
    }
    pthread_mutex_unlock(&ws_mx);
    RET(0);
}
static void ws_WSAGetLastError(CPU* c) { RET(rd32(c->fs_base + 0x34)); }
static void ws_WSASetLastError(CPU* c) { hle_set_last_error(c, ARG(0)); }
static void ws_socket(CPU* c) {
    pthread_mutex_lock(&ws_mx);
    int started = ws_starts != 0;
    uint64_t epoch = ws_epoch;
    pthread_mutex_unlock(&ws_mx);
    if (!started) { ws_fail(c, 10093); return; }
    if (ARG(0) != 2) { ws_fail(c, 10047); return; }
    if (ARG(1) != 1 && ARG(1) != 2) { ws_fail(c, 10044); return; }
    ws_adopt(c, socket(AF_INET, (ARG(1) == 1 ? SOCK_STREAM : SOCK_DGRAM) | SOCK_CLOEXEC, ARG(2)), epoch);
}
static void ws_closesocket(CPU* c) {
    pthread_mutex_lock(&ws_mx);
    int i = ws_find(ARG(0));
    unsigned error = ws_starts ? 10038 : 10093;
    if (i >= 0) ws_close_slot(i, 1);
    pthread_mutex_unlock(&ws_mx);
    if (i < 0) ws_fail(c, error); else RET(0);
}
static int ws_addr_in(CPU* c, uint32_t p, uint32_t n, struct sockaddr_in* a) {
    if ((int32_t)n < 16 || !me2_guest_span(p, 16)) { ws_fail(c, 10014); return 0; }
    if (rd16(p) != 2) { ws_fail(c, 10047); return 0; }
    *a = (struct sockaddr_in){ .sin_family = AF_INET, .sin_port = rd16(p + 2), .sin_addr.s_addr = rd32(p + 4) };
    return 1;
}
static int ws_addr_out_ok(CPU* c, uint32_t p, uint32_t n) {
    if (me2_guest_span(p, 16) && me2_guest_span(n, 4) && (int32_t)rd32(n) >= 16) return 1;
    ws_fail(c, 10014); return 0;
}
static void ws_addr_out(uint32_t p, uint32_t n, const struct sockaddr_in* a) {
    memset(M + p, 0, 16);
    wr16(p, 2); wr16(p + 2, a->sin_port); wr32(p + 4, a->sin_addr.s_addr); wr32(n, 16);
}
static void ws_bind_connect(CPU* c, int bind_socket) {
    int fd = ws_fd(c, ARG(0), NULL); if (fd < 0) return;
    struct sockaddr_in a;
    if (!ws_addr_in(c, ARG(1), ARG(2), &a)) { close(fd); return; }
    int r = bind_socket ? bind(fd, (struct sockaddr*)&a, sizeof a) : connect(fd, (struct sockaddr*)&a, sizeof a);
    if (r < 0 && !bind_socket && errno == EINPROGRESS) errno = EAGAIN;
    ws_result(c, fd, r);
}
static void ws_bind(CPU* c) { ws_bind_connect(c, 1); }
static void ws_connect(CPU* c) { ws_bind_connect(c, 0); }
static void ws_listen(CPU* c) {
    int fd = ws_fd(c, ARG(0), NULL); if (fd >= 0) ws_result(c, fd, listen(fd, (int32_t)ARG(1)));
}
static void ws_shutdown(CPU* c) {
    int fd = ws_fd(c, ARG(0), NULL); if (fd >= 0) ws_result(c, fd, shutdown(fd, (int32_t)ARG(1)));
}
static void ws_name(CPU* c, int peer) {
    uint32_t p = ARG(1), n = ARG(2);
    int fd = ws_fd(c, ARG(0), NULL); if (fd < 0) return;
    if (!ws_addr_out_ok(c, p, n)) { close(fd); return; }
    struct sockaddr_in a; socklen_t len = sizeof a;
    int r = peer ? getpeername(fd, (struct sockaddr*)&a, &len) : getsockname(fd, (struct sockaddr*)&a, &len);
    if (!r) ws_addr_out(p, n, &a);
    ws_result(c, fd, r);
}
static void ws_getsockname(CPU* c) { ws_name(c, 0); }
static void ws_getpeername(CPU* c) { ws_name(c, 1); }
static void ws_accept(CPU* c) {
    uint32_t p = ARG(1), n = ARG(2);
    uint64_t epoch;
    int fd = ws_fd(c, ARG(0), &epoch); if (fd < 0) return;
    if (p && !ws_addr_out_ok(c, p, n)) { close(fd); return; }
    struct sockaddr_in a; socklen_t len = sizeof a;
    int f = accept4(fd, (struct sockaddr*)&a, &len, SOCK_CLOEXEC);
    int error = errno;
    if (f >= 0 && (fcntl(fd, F_GETFL) & O_NONBLOCK)) {
        if (fcntl(f, F_SETFL, O_NONBLOCK) < 0) { error = errno; close(f); f = -1; }
    }
    close(fd);
    errno = error;
    if (ws_adopt(c, f, epoch) != UINT32_MAX && p) ws_addr_out(p, n, &a);
}

static int ws_flags(CPU* c, uint32_t guest, int sending, int* flags) {
    unsigned allowed = sending ? 5 : 11; /* OOB, PEEK (read), DONTROUTE (write), WAITALL (read) */
    if (guest & ~allowed) { ws_fail(c, 10045); return 0; }
    *flags = sending ? MSG_NOSIGNAL : 0;
    if (guest & 1) *flags |= MSG_OOB;
    if (guest & 2) *flags |= MSG_PEEK;
    if (guest & 4) *flags |= MSG_DONTROUTE;
    if (guest & 8) *flags |= MSG_WAITALL;
    return 1;
}
static void ws_io(CPU* c, int sending, int addressed) {
    uint32_t p = ARG(1), len = ARG(2), a = addressed ? ARG(4) : 0, n = addressed ? ARG(5) : 0;
    int fd = ws_fd(c, ARG(0), NULL); if (fd < 0) return;
    if ((int32_t)len < 0 || (len && !me2_guest_span(p, len))) { close(fd); ws_fail(c, 10014); return; }
    int flags;
    struct sockaddr_in addr; socklen_t addrlen = sizeof addr;
    if (!ws_flags(c, ARG(3), sending, &flags) ||
        (a && !(sending ? ws_addr_in(c, a, n, &addr) : ws_addr_out_ok(c, a, n)))) { close(fd); return; }
    int r;
    if (sending) r = sendto(fd, M + p, len, flags, a ? (struct sockaddr*)&addr : NULL, a ? addrlen : 0);
    else {
        struct iovec iov = { M + p, len };
        struct msghdr m = { .msg_iov = &iov, .msg_iovlen = 1,
                           .msg_name = a ? &addr : NULL, .msg_namelen = a ? addrlen : 0 };
        /* Linux uses EAGAIN for both an empty nonblocking socket and an
         * expired blocking SO_RCVTIMEO. Snapshot the mode/options for this call. */
        struct timeval tv = {0}; socklen_t tvlen = sizeof tv;
        int mode = fcntl(fd, F_GETFL);
        int timed = mode >= 0 && !(mode & O_NONBLOCK) &&
                    !getsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, &tvlen) && (tv.tv_sec || tv.tv_usec);
        r = recvmsg(fd, &m, flags);
        if (r < 0 && errno == EAGAIN && timed) errno = ETIMEDOUT;
        if (r >= 0 && a && m.msg_namelen >= addrlen) ws_addr_out(a, n, &addr);
        if (r >= 0 && (m.msg_flags & MSG_TRUNC)) { r = -1; errno = EMSGSIZE; }
    }
    ws_result(c, fd, r);
}
static void ws_send(CPU* c) { ws_io(c, 1, 0); }
static void ws_sendto(CPU* c) { ws_io(c, 1, 1); }
static void ws_recv(CPU* c) { ws_io(c, 0, 0); }
static void ws_recvfrom(CPU* c) { ws_io(c, 0, 1); }

static void ws_sockopt(CPU* c, int set) {
    int fd = ws_fd(c, ARG(0), NULL); if (fd < 0) return;
    uint32_t p = ARG(3), l = ARG(4), guest_opt = ARG(2);
    int level = 0, opt = 0;
    if (ARG(1) == 0xffff) {
        level = SOL_SOCKET;
        switch (guest_opt) {
        case 4: opt = SO_REUSEADDR; break;
        case 8: opt = SO_KEEPALIVE; break;
        case 16: opt = SO_DONTROUTE; break;
        case 32: opt = SO_BROADCAST; break;
        case 128: opt = SO_LINGER; break;
        case 256: opt = SO_OOBINLINE; break;
        case 0x1001: opt = SO_SNDBUF; break;
        case 0x1002: opt = SO_RCVBUF; break;
        case 0x1005: opt = SO_SNDTIMEO; break;
        case 0x1006: opt = SO_RCVTIMEO; break;
        case 0x1007: opt = SO_ERROR; break;
        case 0x1008: opt = SO_TYPE; break;
        }
    } else if (ARG(1) == 6 && guest_opt == 1) { level = IPPROTO_TCP; opt = TCP_NODELAY; }
    if (!opt) { close(fd); ws_fail(c, 10042); return; }
    if (!me2_guest_span(p, 4) || (!set && !me2_guest_span(l, 4)) || (int32_t)(set ? l : rd32(l)) < 4) {
        close(fd); ws_fail(c, 10014); return;
    }
    union { int integer; struct linger linger; struct timeval tv; } v = {0};
    int timeout = level == SOL_SOCKET && (opt == SO_SNDTIMEO || opt == SO_RCVTIMEO);
    int linger = level == SOL_SOCKET && opt == SO_LINGER;
    socklen_t n = timeout ? sizeof v.tv : linger ? sizeof v.linger : sizeof v.integer;
    if (set) {
        if (timeout) { v.tv.tv_sec = rd32(p) / 1000; v.tv.tv_usec = (rd32(p) % 1000) * 1000; }
        else if (linger) { v.linger.l_onoff = rd16(p); v.linger.l_linger = rd16(p + 2); }
        else v.integer = rd32(p);
    }
    int r = set ? setsockopt(fd, level, opt, &v, n) : getsockopt(fd, level, opt, &v, &n);
    if (!r && !set) {
        if (timeout) wr32(p, (uint64_t)v.tv.tv_sec * 1000 + v.tv.tv_usec / 1000);
        else if (linger) { wr16(p, v.linger.l_onoff); wr16(p + 2, v.linger.l_linger); }
        else wr32(p, level == SOL_SOCKET && opt == SO_ERROR && v.integer ? ws_errno(v.integer) : (uint32_t)v.integer);
        wr32(l, 4);
    }
    ws_result(c, fd, r);
}
static void ws_getsockopt(CPU* c) { ws_sockopt(c, 0); }
static void ws_setsockopt(CPU* c) { ws_sockopt(c, 1); }

static void ws_ioctl(CPU* c, int extended) {
    int fd = ws_fd(c, ARG(0), NULL); if (fd < 0) return;
    const uint32_t nonblock = 0x8004667e, available = 0x4004667f;
    uint32_t op = ARG(1), p = ARG(2), out = p, written = 0;
    if (op != nonblock && op != available) { close(fd); ws_fail(c, 10045); return; }
    if (extended) {
        if (ARG(7) || ARG(8)) { close(fd); ws_fail(c, 10045); return; }
        out = ARG(4); written = ARG(6);
        if (!me2_guest_span(written, 4) || (op == nonblock ? ARG(3) < 4 : ARG(5) < 4)) {
            close(fd); ws_fail(c, 10014); return;
        }
    }
    uint32_t data = op == nonblock ? p : out;
    if (!me2_guest_span(data, 4)) { close(fd); ws_fail(c, 10014); return; }
    int value = op == nonblock && rd32(data) != 0;
    int r = ioctl(fd, op == nonblock ? FIONBIO : FIONREAD, &value);
    if (!r) {
        if (op == available) wr32(data, value);
        if (written) wr32(written, op == available ? 4 : 0);
    }
    ws_result(c, fd, r);
}
static void ws_ioctlsocket(CPU* c) { ws_ioctl(c, 0); }
static void ws_WSAIoctl(CPU* c) { ws_ioctl(c, 1); }

static void ws_select(CPU* c) {
    enum { FD_CAP = 64, MAX_POLL = 3 * FD_CAP };
    struct pollfd fds[MAX_POLL];
    uint32_t handles[MAX_POLL], bases[3] = {ARG(1), ARG(2), ARG(3)};
    unsigned count[3] = {0}, total = 0;
    static const short interest[] = {POLLIN, POLLOUT, POLLPRI};
    static const short ready[] = {POLLIN | POLLHUP | POLLERR, POLLOUT, POLLPRI | POLLERR};
    struct timespec time, *timeout = NULL;
    uint32_t t = ARG(4);
    if (t) {
        if (!me2_guest_span(t, 8)) { ws_fail(c, 10022); return; }
        int32_t seconds = rd32(t), micros = rd32(t + 4);
        if (seconds < 0 || micros < 0 || micros >= 1000000) { ws_fail(c, 10022); return; }
        time = (struct timespec){seconds, micros * 1000}; timeout = &time;
    }
    if (!ws_started(c)) return;
    /* Snapshot the validated PE32 sets before opening any host descriptors.
     * A guest thread can change fd_count at any time; never reread it. */
    uint32_t snapshot[3][FD_CAP];
    unsigned lengths[3] = {0};
    for (int i = 0; i < 3; ++i) {
        uint32_t p = bases[i]; if (!p) continue;
        if (!me2_guest_span(p, 4)) { ws_fail(c, 10014); return; }
        unsigned n = rd32(p);
        if (n > FD_CAP || !me2_guest_span(p, 4 + 4 * n)) { ws_fail(c, 10014); return; }
        lengths[i] = n;
        if (n) memcpy(snapshot[i], M + p + 4, 4 * n);
    }
    for (int i = 0; i < 3; ++i) {
        unsigned start = total;
        for (unsigned j = 0; j < lengths[i]; ++j) {
            uint32_t h = snapshot[i][j];
            unsigned k = start;
            while (k < total && handles[k] != h) ++k;
            if (k < total) continue;
            int fd = ws_fd(c, h, NULL);
            if (fd < 0) goto done;
            fds[total] = (struct pollfd){fd, interest[i], 0}; handles[total++] = h;
        }
        count[i] = total - start;
    }
    if (!total) { ws_fail(c, 10022); return; }
    if (ppoll(fds, total, timeout, NULL) < 0) { ws_fail(c, ws_errno(errno)); goto done; }
    unsigned k = 0, result = 0;
    for (int i = 0; i < 3; ++i) {
        uint32_t p = bases[i]; if (!p) continue;
        unsigned n = 0;
        for (unsigned j = 0; j < count[i]; ++j, ++k)
            if ((fds[k].revents & ready[i]) && (i != 1 || !(fds[k].revents & POLLERR)))
                wr32(p + 4 + 4 * n++, handles[k]);
        wr32(p, n); result += n;
    }
    RET(result);
done:
    for (unsigned j = 0; j < total; ++j) close(fds[j].fd);
}

static void ws_hton16(CPU* c) { RET(__builtin_bswap16(ARG(0))); }
static void ws_hton32(CPU* c) { RET(__builtin_bswap32(ARG(0))); }
static int ws_cstr(uint32_t p, unsigned limit) {
    if (!p) return 0;
    uint64_t span = (UINT64_C(1) << 32) - p;
    return memchr(M + p, 0, span < limit ? span : limit) != NULL;
}
static void ws_inet_addr(CPU* c) {
    struct in_addr a;
    RET(ws_cstr(ARG(0), 256) && inet_aton(GSTR(ARG(0)), &a) ? a.s_addr : UINT32_MAX);
}
static void ws_inet_ntoa(CPU* c) {
    struct in_addr a = {.s_addr = ARG(0)};
    if (!ws_ntoa) ws_ntoa = ghalloc(INET_ADDRSTRLEN, 0);
    if (!ws_ntoa) { hle_set_last_error(c, 10055); RET(0); return; }
    RET(inet_ntop(AF_INET, &a, M + ws_ntoa, INET_ADDRSTRLEN) ? ws_ntoa : 0);
}
static void ws_gethostname(CPU* c) {
    if (!ws_started(c)) return;
    uint32_t p = ARG(0); int32_t n = ARG(1);
    if (n <= 0 || !me2_guest_span(p, n)) { ws_fail(c, 10014); return; }
    char name[256];
    if (gethostname(name, sizeof name)) { ws_fail(c, ws_errno(errno)); return; }
    size_t len = strlen(name) + 1;
    if (len > (uint32_t)n) { ws_fail(c, 10014); return; }
    memcpy(M + p, name, len); RET(0);
}
static void ws_resolve(CPU* c, int reverse) {
    if (!ws_started(c)) { RET(0); return; }
    uint32_t p = ARG(0);
    unsigned error = 10014;
    if (reverse ? ARG(1) != 4 || !me2_guest_span(p, 4) : !ws_cstr(p, 1024)) goto fail;
    if (reverse && ARG(2) != 2) { error = 10047; goto fail; }
    struct hostent h, *result;
    char tmp[8192]; int herr;
    int r = reverse ? gethostbyaddr_r(M + p, 4, AF_INET, &h, tmp, sizeof tmp, &result, &herr) :
                      gethostbyname_r(GSTR(p), &h, tmp, sizeof tmp, &result, &herr);
    if (r || !result) {
        error = r == ERANGE ? 10055 : herr == TRY_AGAIN ? 11002 : herr == NO_RECOVERY ? 11003 : herr == NO_DATA ? 11004 : 11001;
        goto fail;
    }
    if (h.h_addrtype != AF_INET || h.h_length != 4) { error = 11004; goto fail; }
    if (!ws_hostent) ws_hostent = ghalloc(sizeof tmp, 0);
    if (!ws_hostent) { error = 10055; goto fail; }
    uint32_t base = ws_hostent, next = base + 16;
    unsigned aliases = 0, addrs = 0;
    size_t needed = 16 + 8 + strlen(h.h_name) + 1;
    while (h.h_aliases[aliases]) needed += 4 + strlen(h.h_aliases[aliases++]) + 1;
    while (h.h_addr_list[addrs]) { needed += 8; ++addrs; }
    if (needed > sizeof tmp) { error = 10055; goto fail; }
    uint32_t aliasv = next, addrv = aliasv + 4 * (aliases + 1);
    next = addrv + 4 * (addrs + 1);
    wr32(base, next); wr32(base + 4, aliasv); wr16(base + 8, 2); wr16(base + 10, 4); wr32(base + 12, addrv);
    size_t n = strlen(h.h_name) + 1; memcpy(M + next, h.h_name, n); next += n;
    for (unsigned i = 0; i < aliases; ++i) {
        wr32(aliasv + i * 4, next); n = strlen(h.h_aliases[i]) + 1;
        memcpy(M + next, h.h_aliases[i], n); next += n;
    }
    for (unsigned i = 0; i < addrs; ++i) {
        wr32(addrv + i * 4, next); memcpy(M + next, h.h_addr_list[i], 4); next += 4;
    }
    wr32(aliasv + aliases * 4, 0); wr32(addrv + addrs * 4, 0); RET(base); return;
fail:
    hle_set_last_error(c, error); RET(0);
}
static void ws_gethostbyname(CPU* c) { ws_resolve(c, 0); }
static void ws_gethostbyaddr(CPU* c) { ws_resolve(c, 1); }
