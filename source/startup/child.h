#ifndef ME2_STARTUP_CHILD_H
#define ME2_STARTUP_CHILD_H
#include <stdbool.h>
#include <sys/types.h>
#include "status.h"

typedef struct {
    pid_t pid;
    int fd, exit_code, signal_number;
    bool reaped, entry, d3d9, first_present, discard, input_pending;
    unsigned used, revision;
    char line[512], error[512];
    LoadingStatus status;
} StartupChild;

void startup_child_open(StartupChild *, const char *runner, const char *game, const char *images, const char *docs);
void startup_child_poll(StartupChild *);
void startup_child_close(StartupChild *);
#endif
