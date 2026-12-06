#include "events.h"
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int event_fd=-1;
static void (*local_observer)(const char *, void *);
static void *local_context;
static atomic_flag seen_d3d9=ATOMIC_FLAG_INIT;
static atomic_flag seen_present=ATOMIC_FLAG_INIT;

void startup_events_fd(int fd) {
    int flags=fcntl(fd,F_GETFD);
    if (flags>=0 && !fcntl(fd,F_SETFD,flags|FD_CLOEXEC)) event_fd=fd;
}

void startup_set_observer(void (*observer)(const char *, void *), void *context) {
    local_observer=observer;
    local_context=context;
}

static bool send_event(const char *line) {
    if (local_observer) local_observer(line,local_context);
    if (event_fd<0) return false;
    size_t size=strlen(line);
    ssize_t result;
    do { result=write(event_fd,line,size); } while (result<0 && errno==EINTR);
    return result==(ssize_t)size;
}

void startup_progress(const char *kind, unsigned done, unsigned total) {
    char line[64];
    snprintf(line,sizeof(line),"M2\t%s\t%u\t%u\n",kind,done,total);
    send_event(line);
}
bool startup_import_audit(unsigned modules) {
    char line[64];
    snprintf(line,sizeof(line),"M2\tIMPORT_AUDIT\t%u\n",modules);
    return send_event(line);
}
void startup_entry(void) { send_event("M2\tENTRY\n"); }
void startup_d3d9(void) {
    if (!atomic_flag_test_and_set(&seen_d3d9)) send_event("M2\tD3D9\n");
}
void startup_first_present(void) {
    if (!atomic_flag_test_and_set(&seen_present)) send_event("M2\tFIRST_PRESENT\n");
}
void startup_error(const char *message) {
    char line[512];
    snprintf(line,sizeof(line),"M2\tERROR\t%.500s",message);
    for (char *p=line+9; *p; p++) if ((unsigned char)*p<32 || *p==127) *p=' ';
    strcat(line,"\n");
    send_event(line);
    fprintf(stderr,"[me2] %s\n",message);
}
