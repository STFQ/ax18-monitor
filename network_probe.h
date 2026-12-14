#ifndef NETWORK_PROBE_H
#define NETWORK_PROBE_H

#include <poll.h>
#include <stdint.h>

#define PROBE_CONFIG "/etc/ax18-metrics.conf"

int64_t monotonic_ms(void);
int poll_until(struct pollfd *fds, nfds_t count, int64_t deadline);

void probe_init(const char *path);
int probe_start(void);
void probe_once(void);
void probe_push_ok(void);
void probe_emit(void (*emit)(const char *, ...));

#endif
