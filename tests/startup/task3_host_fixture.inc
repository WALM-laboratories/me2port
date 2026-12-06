/* Test-runner only: replace the socket adapter's NSS calls, not the guest
 * marshalling code. No request in this fixture is forwarded to host NSS. */
#include <netdb.h>
#include <sys/socket.h>

static int task3_loopback_host(int match, struct hostent *h, char *buf, size_t cap,
                              struct hostent **result, int *herr) {
    static char name[] = "fixture-loopback", alias[] = "fixture-alias";
    static char ip[] = {127,0,0,1};
    static char *aliases[] = {alias, NULL}, *ips[] = {ip, NULL};
    (void)buf; (void)cap; /* immutable fixture data, stable for the caller */
    *result = NULL;
    *herr = HOST_NOT_FOUND;
    if (match) {
        *h = (struct hostent){ name, aliases, AF_INET, sizeof ip, ips };
        *result = h;
        *herr = 0;
    }
    return 0;
}

int __wrap_gethostbyname_r(const char *name, struct hostent *h, char *buf, size_t cap,
                            struct hostent **result, int *herr) {
    return task3_loopback_host(!strcmp(name,"127.0.0.1"), h, buf, cap, result, herr);
}

int __wrap_gethostbyaddr_r(const void *addr, socklen_t len, int family, struct hostent *h,
                            char *buf, size_t cap, struct hostent **result, int *herr) {
    static const char ip[] = {127,0,0,1};
    return task3_loopback_host(family==AF_INET && len==sizeof ip && !memcmp(addr,ip,sizeof ip),
                               h, buf, cap, result, herr);
}

/* Gate only the chosen recvmsg; pass through to the real kernel operation. */
static pthread_mutex_t task3_rx_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t task3_rx_cv = PTHREAD_COND_INITIALIZER;
static uint32_t task3_rx_buffer;
static int task3_rx_entered;

static void task3_recv_gate(uint32_t buffer, int release) {
    pthread_mutex_lock(&task3_rx_mx);
    task3_rx_buffer = buffer;
    if (release) pthread_cond_broadcast(&task3_rx_cv);
    pthread_mutex_unlock(&task3_rx_mx);
}

static void task3_recv_gate_wait(void) {
    pthread_mutex_lock(&task3_rx_mx);
    while (!task3_rx_entered) pthread_cond_wait(&task3_rx_cv,&task3_rx_mx);
    pthread_mutex_unlock(&task3_rx_mx);
}

ssize_t __real_recvmsg(int, struct msghdr *, int);
ssize_t __wrap_recvmsg(int fd, struct msghdr *msg, int flags) {
    pthread_mutex_lock(&task3_rx_mx);
    if (task3_rx_buffer && msg->msg_iovlen && msg->msg_iov[0].iov_base == M + task3_rx_buffer) {
        task3_rx_entered = 1;
        pthread_cond_broadcast(&task3_rx_cv);
        while (task3_rx_buffer) pthread_cond_wait(&task3_rx_cv,&task3_rx_mx);
    }
    pthread_mutex_unlock(&task3_rx_mx);
    return __real_recvmsg(fd,msg,flags);
}

/* The result waiter announces its actual condition wait. The controller
 * then acquires that wait's mutex, proving the real wait released it. */
#include <semaphore.h>
static sem_t task3_result_entered;
static pthread_mutex_t *task3_result_mutex;
static _Thread_local int task3_watch_wait;

int __real_pthread_cond_wait(pthread_cond_t *, pthread_mutex_t *);
int __wrap_pthread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *mutex) {
    if (task3_watch_wait) {
        task3_watch_wait = 0;
        task3_result_mutex = mutex;
        if (sem_post(&task3_result_entered)) abort();
    }
    return __real_pthread_cond_wait(cond,mutex);
}

static void task3_wait_for_result_waiter(void) {
    while (sem_wait(&task3_result_entered)) if (errno != EINTR) abort();
    pthread_mutex_lock(task3_result_mutex);
    pthread_mutex_unlock(task3_result_mutex);
}
