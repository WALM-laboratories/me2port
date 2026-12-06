#ifndef ME2_STARTUP_EVENTS_H
#define ME2_STARTUP_EVENTS_H

#include <stdbool.h>

void startup_set_observer(void (*observer)(const char *, void *), void *context);
void startup_events_fd(int fd);
void startup_progress(const char *kind, unsigned done, unsigned total);
bool startup_import_audit(unsigned modules);
void startup_entry(void);
void startup_d3d9(void);
void startup_first_present(void);
void startup_error(const char *message);

#endif
