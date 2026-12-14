#define _GNU_SOURCE
#include "second_sample.h"
#include "network_probe.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <net/if.h>
#include <linux/icmp.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define WAN_DEVICE "pppoe-wan"
#define HISTORY 900
#define MAX_BATCH 120
#define TIMEOUT_MS 850
#define WAN_COUNTERS 6

enum { PROBE_ERROR = -2, PROBE_MISS = -1 };
static const char *const targets[] = {"223.5.5.5", "119.29.29.29"};

struct sample {
    time_t timestamp;
    int rtt_us[2], period_ms;
    uint64_t wan[WAN_COUNTERS];
};

struct wan_reading {
    int64_t at;
    unsigned ifindex;
    uint64_t counters[WAN_COUNTERS];
};

static struct sample history[HISTORY];
static uint64_t recorded, acknowledged;
static int started;
static pthread_mutex_t history_lock = PTHREAD_MUTEX_INITIALIZER;

static int read_wan(uint64_t counters[WAN_COUNTERS]) {
    FILE *f = fopen("/proc/net/dev", "r");
    if (!f) return 0;
    char line[768];
    int ok = 0;
    while (fgets(line, sizeof line, f)) {
        char *field = line + strspn(line, " \t");
        if (strncmp(field, WAN_DEVICE ":", sizeof WAN_DEVICE)) continue;
        uint64_t rx_bytes, rx_packets, rx_errors, rx_drop, tx_bytes, tx_packets, tx_errors, tx_drop;
        ok = sscanf(field + sizeof WAN_DEVICE,
                    " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %*s %*s %*s %*s"
                    " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64,
                    &rx_bytes, &rx_packets, &rx_errors, &rx_drop,
                    &tx_bytes, &tx_packets, &tx_errors, &tx_drop) == 8;
        if (ok) {
            const uint64_t values[] = {rx_bytes, tx_bytes, rx_drop, tx_drop, rx_errors, tx_errors};
            memcpy(counters, values, sizeof values);
        }
        break;
    }
    fclose(f);
    return ok;
}

static void wan_delta(struct sample *sample, struct wan_reading *previous, unsigned ifindex, int64_t now) {
    struct wan_reading current = {.ifindex = ifindex, .at = now};
    if (!ifindex || !read_wan(current.counters)) current.ifindex = 0;
    int64_t period = now - previous->at;
    if (current.ifindex && current.ifindex == previous->ifindex && period >= 800 && period <= 1200) {
        sample->period_ms = period;
        for (int i = 0; i < WAN_COUNTERS; ++i) {
            if (current.counters[i] < previous->counters[i]) {
                sample->period_ms = 0;
                memset(sample->wan, 0, sizeof sample->wan);
                break;
            }
            sample->wan[i] = current.counters[i] - previous->counters[i];
        }
    }
    *previous = current;
}

static int open_ping(void) {
    int fd = socket(AF_INET, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, IPPROTO_ICMP);
    if (fd < 0) return -1;
    const uint32_t filter = ~(UINT32_C(1) << ICMP_ECHOREPLY);
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, WAN_DEVICE, sizeof WAN_DEVICE) ||
        setsockopt(fd, SOL_RAW, ICMP_FILTER, &filter, sizeof filter)) {
        close(fd);
        return -1;
    }
    return fd;
}

static int64_t monotonic_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * INT64_C(1000000) + t.tv_nsec / 1000;
}

static void checksum(unsigned char *packet, size_t size) {
    unsigned sum = 0;
    for (size_t i = 0; i < size; i += 2) sum += (packet[i] << 8) | packet[i + 1];
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    unsigned complement = (~sum) & 0xffff;
    packet[2] = complement >> 8;
    packet[3] = complement & 255;
}

static void ping_round(int fd, struct sample *sample, int64_t deadline) {
    struct sockaddr_in peers[2] = {{.sin_family = AF_INET}, {.sin_family = AF_INET}};
    int64_t sent[2] = {0};
    unsigned char packet[2][16] = {{ICMP_ECHO}, {ICMP_ECHO}};
    unsigned pending = 0;
    for (unsigned i = 0; i < 2; ++i) {
        inet_pton(AF_INET, targets[i], &peers[i].sin_addr);
        uint16_t id = htons(getpid());
        memcpy(packet[i] + 4, &id, sizeof id);
        packet[i][7] = i;
        int64_t now = monotonic_us();
        memcpy(packet[i] + 8, &now, sizeof now);
        checksum(packet[i], sizeof packet[i]);
        if (sendto(fd, packet[i], sizeof packet[i], 0, (struct sockaddr *)&peers[i], sizeof peers[i]) >= 0) {
            sample->rtt_us[i] = PROBE_MISS;
            sent[i] = now;
            ++pending;
        } else if (errno == ENETDOWN || errno == ENETUNREACH || errno == EHOSTUNREACH) {
            sample->rtt_us[i] = PROBE_MISS;
        }
    }
    struct pollfd ready = {.fd = fd, .events = POLLIN};
    while (pending && poll_until(&ready, 1, deadline) > 0 && (ready.revents & POLLIN)) {
        unsigned char response[128];
        struct sockaddr_in from;
        socklen_t length = sizeof from;
        ssize_t size = recvfrom(fd, response, sizeof response, 0, (struct sockaddr *)&from, &length);
        if (size < 20) continue;
        unsigned header = (response[0] & 15) * 4;
        if (header < 20 || (size_t)size < header + sizeof packet[0]) continue;
        const unsigned char *echo = response + header;
        unsigned i = echo[7];
        if (echo[0] != ICMP_ECHOREPLY || echo[1] || i >= 2 || !sent[i] ||
            from.sin_addr.s_addr != peers[i].sin_addr.s_addr ||
            memcmp(echo + 4, packet[i] + 4, sizeof packet[i] - 4)) continue;
        sample->rtt_us[i] = monotonic_us() - sent[i];
        sent[i] = 0;
        --pending;
    }
}

static void *sample_loop(void *argument) {
    (void)argument;
    int fd = -1;
    unsigned bound_index = 0;
    struct wan_reading previous = {0};
    struct timespec wall;
    clock_gettime(CLOCK_REALTIME, &wall);
    int64_t next = monotonic_ms() + (1250 - wall.tv_nsec / 1000000) % 1000;
    for (;;) {
        struct timespec tick = {.tv_sec = next / 1000, .tv_nsec = next % 1000 * 1000000};
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &tick, NULL) == EINTR) {}
        int64_t now = monotonic_ms();
        struct sample sample = {.timestamp = time(NULL), .rtt_us = {PROBE_ERROR, PROBE_ERROR}};
        unsigned ifindex = if_nametoindex(WAN_DEVICE);
        wan_delta(&sample, &previous, ifindex, now);
        if (ifindex != bound_index) {
            if (fd >= 0) close(fd);
            fd = -1;
            bound_index = ifindex;
        }
        if (!ifindex) sample.rtt_us[0] = sample.rtt_us[1] = PROBE_MISS;
        else {
            if (fd < 0) fd = open_ping();
            if (fd >= 0) ping_round(fd, &sample, now + TIMEOUT_MS);
        }
        pthread_mutex_lock(&history_lock);
        if (!recorded || sample.timestamp != history[(recorded - 1) % HISTORY].timestamp) {
            history[recorded % HISTORY] = sample;
            ++recorded;
        }
        pthread_mutex_unlock(&history_lock);
        now = monotonic_ms();
        do { next += 1000; } while (next <= now);
    }
    return NULL;
}

int second_sample_start(void) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, sample_loop, NULL) != 0) return 0;
    pthread_detach(thread);
    started = 1;
    return 1;
}

int second_sample_latest(int rtt_us[2]) {
    if (!started) return 0;
    rtt_us[0] = rtt_us[1] = PROBE_ERROR;
    pthread_mutex_lock(&history_lock);
    if (recorded) {
        const struct sample *sample = &history[(recorded - 1) % HISTORY];
        time_t age = time(NULL) - sample->timestamp;
        if (age >= 0 && age <= 2) memcpy(rtt_us, sample->rtt_us, sizeof sample->rtt_us);
    }
    pthread_mutex_unlock(&history_lock);
    return 1;
}

uint64_t second_sample_emit(void (*emit)(const char *, ...)) {
    struct sample batch[MAX_BATCH];
    pthread_mutex_lock(&history_lock);
    uint64_t begin = recorded - acknowledged > HISTORY ? recorded - HISTORY : acknowledged;
    unsigned count = recorded - begin > MAX_BATCH ? MAX_BATCH : recorded - begin;
    for (unsigned i = 0; i < count; ++i) batch[i] = history[(begin + i) % HISTORY];
    pthread_mutex_unlock(&history_lock);
    for (unsigned i = 0; i < count; ++i) {
        const struct sample *s = &batch[i];
        emit("# AX18_SECOND %" PRIdMAX " %d %d %d"
             " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 "\n",
             (intmax_t)s->timestamp, s->rtt_us[0], s->rtt_us[1], s->period_ms,
             s->wan[0], s->wan[1], s->wan[2], s->wan[3], s->wan[4], s->wan[5]);
    }
    return begin + count;
}

void second_sample_ack(uint64_t through) {
    pthread_mutex_lock(&history_lock);
    if (through > acknowledged && through <= recorded) acknowledged = through;
    pthread_mutex_unlock(&history_lock);
}
