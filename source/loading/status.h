#ifndef ME2_LOADING_STATUS_H
#define ME2_LOADING_STATUS_H
#include <stddef.h>
#include <stdbool.h>

typedef struct {
    const char *phase, *failure;
    unsigned files, file_total, libraries, library_total, shaders, compiled, cached;
    bool shaders_unknown;
} LoadingStatus;
void loading_status_format(char *, size_t, const LoadingStatus *);
#endif
