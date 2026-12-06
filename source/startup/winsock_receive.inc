/* PE32 WSA receive buffers and event-based overlapped completion.
 * Order: ws_mx -> VM copy lock or g_kmx. Workers never use a guest CPU/TEB. */
#include <sys/eventfd.h>

#define RX_VECTORS 64u
#define RX_BYTES (16u * 1024u * 1024u)
#define RX_PENDING_LIMIT 64u
#define RX_RECORD_LIMIT 4096u

enum { RX_ABORTED = 995, RX_INCOMPLETE = 996, RX_PENDING = 997 };
typedef struct {
    uint32_t len, addr; /* WSABUF32 */
} RxBuf;
typedef struct {
    RxBuf buf[RX_VECTORS];
    uint32_t count, size, from, fromlen;
    int flags;
} RxArgs;

typedef struct RxOp {
    struct RxOp *next;
    RxArgs args;
    uint32_t socket, overlapped, issuer, bytes;
    unsigned error, refs;
    int fd, wake;
    KObj *event;
} RxOp;

/* The list owns one reference until close or OVERLAPPED reuse. A worker and
 * an in-progress result query each own their own ref, even across close. */
static RxOp *rx_first, **rx_tail = &rx_first;
static unsigned rx_records, rx_workers;
static pthread_cond_t rx_cv = PTHREAD_COND_INITIALIZER;

/* Called only after TerminateThread drops g_kmx. Acquire ws_mx so the
 * termination predicate cannot miss the broadcast on entry to cond_wait. */
static void rx_wake_terminated_waiters(void) {
    pthread_mutex_lock(&ws_mx);
    pthread_cond_broadcast(&rx_cv);
    pthread_mutex_unlock(&ws_mx);
}

static void rx_unref(RxOp *op) {
    if (!--op->refs) free(op);
}
static void rx_unlink(RxOp **pos) {
    RxOp *op = *pos;
    *pos = op->next;
    if (!*pos) rx_tail = pos;
    --rx_records;
    rx_unref(op);
}

static int rx_snapshot(CPU *c, RxArgs *a, int from, uint32_t ov) {
    a->count = ARG(2);
    if (!a->count || a->count > RX_VECTORS) { ws_fail(c, 10022); return 0; }
    uint32_t flags;
    if (!me2_guest_read(a->buf, ARG(1), a->count * sizeof *a->buf) ||
        !me2_guest_read(&flags, ARG(4), 4) || !me2_guest_access(ARG(4), 4, 1)) goto fault;
    if (!ws_flags(c, flags, 0, &a->flags)) return 0;
    /* Don't silently complete a nonblocking partial stream WAITALL. */
    if (ov && (a->flags & MSG_WAITALL)) { ws_fail(c, 10045); return 0; }
    for (unsigned i = 0; i < a->count; ++i) {
        RxBuf b = a->buf[i];
        if (b.len > RX_BYTES - a->size) { ws_fail(c, 10055); return 0; }
        if (b.len && !me2_guest_access(b.addr, b.len, 1)) goto fault;
        a->size += b.len;
    }
    if (from && ARG(5)) {
        a->from = ARG(5); a->fromlen = ARG(6);
        uint32_t size;
        if (!me2_guest_read(&size, a->fromlen, 4) || (int32_t)size < 16 ||
            !me2_guest_access(a->fromlen, 4, 1) || !me2_guest_access(a->from, 16, 1)) goto fault;
    }
    if ((!ov || ARG(3)) && !me2_guest_access(ARG(3), 4, 1)) goto fault;
    return 1;
fault:
    ws_fail(c, 10014); return 0;
}

/* Returns a Winsock error, or zero. Host receive never targets guest memory:
 * each eventual write rechecks guest permission (including after a wait). */
static unsigned rx_receive(int fd, const RxArgs *a, int async, uint32_t *bytes) {
    *bytes = 0;
    unsigned error = 0;
    char empty, *data = a->size ? malloc(a->size) : &empty;
    if (!data) return 10055;
    struct sockaddr_in addr = {0};
    struct iovec b = { data, a->size };
    struct msghdr m = { .msg_iov = &b, .msg_iovlen = 1,
                         .msg_name = a->from ? &addr : NULL, .msg_namelen = a->from ? sizeof addr : 0 };
    int timed = 0;
    if (!async) {
        struct timeval tv; socklen_t len = sizeof tv;
        int mode = fcntl(fd, F_GETFL);
        timed = mode >= 0 && !(mode & O_NONBLOCK) &&
                !getsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, &len) && (tv.tv_sec || tv.tv_usec);
    }
    ssize_t r = recvmsg(fd, &m, a->flags | (async ? MSG_DONTWAIT : 0));
    if (r < 0) { error = errno == EAGAIN && timed ? 10060 : ws_errno(errno); goto done; }

    uint32_t n = r, copied = 0;
    for (unsigned i = 0; n && i < a->count; ++i) {
        uint32_t chunk = n < a->buf[i].len ? n : a->buf[i].len;
        if (chunk && !me2_guest_write(a->buf[i].addr, data + copied, chunk)) { error = 10014; goto done; }
        n -= chunk;
        copied += chunk;
    }
    if (a->from && m.msg_namelen >= sizeof addr) {
        uint16_t src[8] = {2, addr.sin_port};
        memcpy(src + 2, &addr.sin_addr.s_addr, 4);
        uint32_t len = sizeof src;
        if (!me2_guest_write(a->from, src, sizeof src) || !me2_guest_write(a->fromlen, &len, 4)) {
            error = 10014; goto done;
        }
    }
    *bytes = copied;
    if (m.msg_flags & MSG_TRUNC) error = 10040;
done:
    if (a->size) free(data);
    return error;
}

static unsigned rx_status(unsigned error) {
    switch (error) {
    case 0: return 0;
    case RX_PENDING: return 0x103;
    case RX_ABORTED: return 0xc0000120; /* STATUS_CANCELLED */
    case 10014: return 0xc0000005;    /* STATUS_ACCESS_VIOLATION */
    case 10040: return 0x80000005;    /* STATUS_BUFFER_OVERFLOW */
    default: return 0xc0000001;       /* STATUS_UNSUCCESSFUL; exact error in op */
    }
}

/* Called under ws_mx. Final WSACleanup wakes internal waiters, not guest events. */
static void rx_finish(RxOp *op, unsigned error, uint32_t bytes, int signal_event) {
    uint32_t result[2] = { rx_status(error), bytes };
    if (!me2_guest_write(op->overlapped, result, sizeof result) && error != RX_ABORTED) error = 10014;
    op->error = error;
    op->bytes = bytes;
    if (op->event) {
        pthread_mutex_lock(&g_kmx);
        if (signal_event) { op->event->signaled = 1; kwake(); }
        ko_release(op->event);
        pthread_mutex_unlock(&g_kmx);
        op->event = NULL;
    }
    pthread_cond_broadcast(&rx_cv);
}

static void rx_cancel(RxOp *op, int signal_event) {
    if (op->error != RX_PENDING) return;
    rx_finish(op, RX_ABORTED, 0, signal_event);
    /* Nonblocking eventfd starts at zero and is signalled once. */
    uint64_t one = 1;
    while (write(op->wake, &one, sizeof one) < 0 && errno == EINTR) {}
}

static void rx_exit_thread(uint32_t issuer) {
    pthread_mutex_lock(&ws_mx);
    for (RxOp *op = rx_first; op; op = op->next)
        if (op->issuer == issuer) rx_cancel(op, 1);
    pthread_mutex_unlock(&ws_mx);
}

static void rx_close(uint32_t socket, int signal_event) {
    for (RxOp **pos = &rx_first; *pos;) {
        RxOp *op = *pos;
        if (op->socket != socket) { pos = &op->next; continue; }
        rx_cancel(op, signal_event);
        rx_unlink(pos);
    }
}

static int rx_earlier(RxOp *op) {
    for (RxOp *p = rx_first; p && p != op; p = p->next)
        if (p->socket == op->socket && p->error == RX_PENDING) return 1;
    return 0;
}

static void *rx_worker(void *arg) {
    RxOp *op = arg;
    pthread_mutex_lock(&ws_mx);
    while (op->error == RX_PENDING && rx_earlier(op)) pthread_cond_wait(&rx_cv, &ws_mx);
    while (op->error == RX_PENDING) {
        struct pollfd fds[2] = {{op->fd, (op->args.flags & MSG_OOB) ? POLLPRI : POLLIN, 0}, {op->wake, POLLIN, 0}};
        pthread_mutex_unlock(&ws_mx);
        int n;
        do { n = poll(fds, 2, -1); } while (n < 0 && errno == EINTR);
        int error = errno;
        pthread_mutex_lock(&ws_mx);
        if (op->error != RX_PENDING) break;
        uint32_t bytes = 0;
        unsigned status = n < 0 ? ws_errno(error) : rx_receive(op->fd, &op->args, 1, &bytes);
        if (status != 10035) rx_finish(op, status, bytes, 1);
    }
    close(op->fd); close(op->wake);
    --rx_workers;
    rx_unref(op);
    pthread_mutex_unlock(&ws_mx);
    return NULL;
}

static unsigned rx_queue(RxOp *op, int fd) {
    if (rx_workers == RX_PENDING_LIMIT) return 10055;
    op->fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (op->fd < 0) return ws_errno(errno);
    op->wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (op->wake < 0) { unsigned e = ws_errno(errno); close(op->fd); return e; }
    pthread_attr_t attr;
    pthread_t thread;
    int e = pthread_attr_init(&attr);
    if (!e) {
        e = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (!e) e = pthread_create(&thread, &attr, rx_worker, op);
        pthread_attr_destroy(&attr);
    }
    if (e) { close(op->fd); close(op->wake); return 10055; }
    ++op->refs; ++rx_workers;
    return RX_PENDING;
}

static void rx_submit(CPU *c, int fd, uint32_t ov, const RxArgs *args) {
    uint32_t socket = ARG(0), layout[5], bytes = 0;
    unsigned error = 0;
    if (!me2_guest_read(layout, ov, sizeof layout) || !me2_guest_access(ov, sizeof layout, 1)) {
        ws_fail(c, 10014); return;
    }
    /* Require an explicit guest event: no APC, socket-signal or completion port. */
    if (!(layout[4] & ~1u)) { ws_fail(c, 10045); return; }
    RxOp *op = calloc(1, sizeof *op);
    if (!op) { ws_fail(c, 10055); return; }
    op->args = *args; op->socket = socket; op->overlapped = ov;
    op->issuer = cur_tid(c); op->error = RX_PENDING; op->refs = 1;
    pthread_mutex_lock(&ws_mx);
    int i = ws_find(socket);
    if (i < 0) { error = ws_starts ? 10038 : 10093; goto fail; }
    RxOp **previous = &rx_first;
    while (*previous && (*previous)->overlapped != ov) previous = &(*previous)->next;
    if (*previous && (*previous)->error == RX_PENDING) { error = 10022; goto fail; }
    if (!*previous && rx_records == RX_RECORD_LIMIT) { error = 10055; goto fail; }
    pthread_mutex_lock(&g_kmx);
    KObj *event = ko_get(layout[4] & ~1u);
    if (event && event->type == KO_EVENT) { ++event->refs; op->event = event; }
    pthread_mutex_unlock(&g_kmx);
    if (!op->event) { error = 6; goto fail; }
    error = rx_earlier(op) ? 10035 : rx_receive(fd, args, 1, &bytes);
    if (error == 10035) {
        uint32_t pending[2] = { rx_status(RX_PENDING), 0 };
        if (!me2_guest_write(ov, pending, sizeof pending)) { error = 10014; goto fail; }
        error = rx_queue(op, fd);
        if (error != RX_PENDING) {
            me2_guest_write(ov, layout, sizeof pending);
            goto fail;
        }
        pthread_mutex_lock(&g_kmx);
        op->event->signaled = 0;
        pthread_mutex_unlock(&g_kmx);
    } else if (error) goto fail;
    else if (!(ARG(3) ? me2_guest_write_pair(ARG(3), bytes, ARG(4), 0) :
                         me2_guest_write(ARG(4), &(uint32_t){0}, 4))) {
        error = 10014; goto fail;
    }
    if (*previous) rx_unlink(previous);
    *rx_tail = op;
    rx_tail = &op->next;
    ++rx_records;
    if (error != RX_PENDING) {
        rx_finish(op, 0, bytes, 1);
        error = op->error;
    }
    pthread_mutex_unlock(&ws_mx);
    if (error) ws_fail(c, error); else RET(0);
    return;
fail:
    if (op->event) {
        pthread_mutex_lock(&g_kmx); ko_release(op->event); pthread_mutex_unlock(&g_kmx);
    }
    pthread_mutex_unlock(&ws_mx);
    free(op);
    ws_fail(c, error);
}

static void ws_receive(CPU *c, int from) {
    uint32_t ov = ARG(from ? 7 : 5);
    if (ARG(from ? 8 : 6)) { ws_fail(c, 10045); return; } /* completion routine/APC */
    int fd = ws_fd(c, ARG(0), NULL);
    if (fd < 0) return;
    if (from) {
        /* Query the pinned descriptor, not a handle looked up a second time.
         * On stream sockets WinSock ignores both optional address arguments. */
        int type; socklen_t len = sizeof type;
        if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len) < 0) {
            ws_result(c, fd, -1); return;
        }
        from = type != SOCK_STREAM;
    }
    RxArgs args = {0};
    if (!rx_snapshot(c, &args, from, ov)) { close(fd); return; }
    if (ov) { rx_submit(c, fd, ov, &args); close(fd); return; }
    uint32_t bytes;
    unsigned error = rx_receive(fd, &args, 0, &bytes);
    close(fd);
    if ((!error || error == 10040) && !me2_guest_write_pair(ARG(3), bytes, ARG(4), 0)) error = 10014;
    if (error) ws_fail(c, error); else RET(0);
}
static void ws_WSARecv(CPU *c) { ws_receive(c, 0); }
static void ws_WSARecvFrom(CPU *c) { ws_receive(c, 1); }

static void ws_WSAGetOverlappedResult(CPU *c) {
    uint32_t s = ARG(0), ov = ARG(1), nb = ARG(2), flags = ARG(4);
    unsigned error;
    pthread_mutex_lock(&ws_mx);
    if (!ws_starts) { error = 10093; goto fail; }
    if (ws_find(s) < 0) { error = 10038; goto fail; }
    if (!me2_guest_access(nb, 4, 1) || !me2_guest_access(flags, 4, 1)) { error = 10014; goto fail; }
    RxOp *op = rx_first;
    while (op && (op->socket != s || op->overlapped != ov)) op = op->next;
    if (!op) { error = 10022; goto fail; }
    ++op->refs;
    GThread *self = self_thread();
    int terminated;
    while (!(terminated = __atomic_load_n(&self->terminated, __ATOMIC_ACQUIRE)) &&
           op->error == RX_PENDING && ARG(3))
        pthread_cond_wait(&rx_cv, &ws_mx);
    if (terminated) {
        rx_unref(op);
        pthread_mutex_unlock(&ws_mx);
        hle_thread_check(); /* no socket lock or operation ref across guest thread exit */
        hle_set_last_error(c, RX_ABORTED); RET(0); return;
    }
    error = op->error;
    uint32_t bytes = op->bytes;
    rx_unref(op);
    if (!error && !me2_guest_write_pair(nb, bytes, flags, 0)) error = 10014;
    if (!error) { pthread_mutex_unlock(&ws_mx); RET(1); return; }
    if (error == RX_PENDING) error = RX_INCOMPLETE;
fail:
    pthread_mutex_unlock(&ws_mx);
    hle_set_last_error(c, error); RET(0);
}
