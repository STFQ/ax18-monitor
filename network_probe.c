#define _GNU_SOURCE
#include "network_probe.h"
#include "second_sample.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define LAN "br-lan"
#define WAN "pppoe-wan"
#define WAN_PORT "eth0"
#define FAST_INTERVAL 3
#define SLOW_INTERVAL 10
#define WINDOW 60
#define NSAMPLES 21
#define NEVENTS 4
#define MS_PER_SEC 1000

extern char **environ;

enum { UNKNOWN = -2, MISS = -1 };
enum { LAN_ICMP, MODEM, ALI4, OTHER4, ALI6, OTHER6, PINGS };
enum { ICMP_LAN, TCP_LAN, IPV4, IPV6, DNS4, DNS6, PPPOE, CHECKS };
enum { H_ALI4, H_BAIDU4, H_ALI6, H_BAIDU6, H_DOMAIN4, H_DOMAIN6, HTTPS };
enum { DNS_OK, DNS_TIMEOUT, DNS_RESPONSE_ERROR, DNS_NO_ANSWER, DNS_LOCAL_ERROR };
enum { HTTP_OK, HTTP_DNS, HTTP_TCP, HTTP_TLS, HTTP_RESPONSE, HTTP_LOCAL_ERROR };

static const char *const ping_names[PINGS] = {"lan", "modem", "alidns4", "dnspod4", "alidns6", "baidu6"};
static const char *const check_names[CHECKS] = {"lan", "lan_tcp", "ipv4", "ipv6", "dns4", "dns6", "pppoe"};
static const char *const http_names[HTTPS] = {"alidns4", "baidu4", "alidns6", "baidu6", "domain4", "domain6"};
static const char *const dns_names[] = {"a", "aaaa"};
static const char *const phase_names[] = {"dns", "tcp", "tls", "response"};

static struct config {
    char lan[INET6_ADDRSTRLEN], peer[11], dns4[INET_ADDRSTRLEN], dns6[INET6_ADDRSTRLEN];
    char baidu4[INET_ADDRSTRLEN], baidu6[INET6_ADDRSTRLEN];
    unsigned tcp_port, errors;
} config = {.baidu4 = "183.2.172.177", .baidu6 = "240e:ff:e020:98c:0:ff:b061:c306"};

struct observation { int64_t at; int us; };
struct ping_history { struct observation values[NSAMPLES]; unsigned next, count; };
struct event { int64_t start, duration; time_t began, ended; };
struct status {
    int64_t last, first;
    time_t first_wall;
    int state;
    unsigned misses, events;
    int active;
    struct event recent[NEVENTS];
};

struct http_result { int failure, code; double phase[4]; };
struct dns_result { int failure, rcode, elapsed; };
static struct {
    struct ping_history ping[PINGS];
    struct status status[CHECKS];
    struct http_result http[HTTPS];
    struct dns_result dns[2][2];
    int64_t fast_at, slow_at;
    time_t last_push;
    int carrier, route4, route6, prefix6, peer_mode, peer_latency;
    int pppoe_uptime, modem_up;
    unsigned reconnects;
} data;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

int64_t monotonic_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * INT64_C(1000) + t.tv_nsec / 1000000;
}

int poll_until(struct pollfd *fds, nfds_t count, int64_t deadline) {
    int ready;
    do {
        int64_t remaining = deadline - monotonic_ms();
        if (remaining <= 0) return 0;
        ready = poll(fds, count, remaining);
    } while (ready < 0 && errno == EINTR);
    return ready;
}

static void sleep_until(int64_t ms) {
    struct timespec t = {.tv_sec = ms / 1000, .tv_nsec = ms % 1000 * 1000000};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR) {}
}

static int family_of(const char *address) {
    unsigned char buf[16];
    if (inet_pton(AF_INET, address, buf) == 1) return AF_INET;
    if (inet_pton(AF_INET6, address, buf) == 1) return AF_INET6;
    return AF_UNSPEC;
}

static int set_address(char *out, size_t size, char *value, int family) {
    int actual = family_of(value);
    if (actual == AF_UNSPEC || (family != AF_UNSPEC && actual != family) || strlen(value) >= size)
        return 0;
    strcpy(out, value);
    return 1;
}

static int config_value(const char *key, char *value) {
    if (!strcmp(key, "lan_target")) return set_address(config.lan, sizeof config.lan, value, AF_UNSPEC);
    if (!strcmp(key, "dns4")) return set_address(config.dns4, sizeof config.dns4, value, AF_INET);
    if (!strcmp(key, "dns6")) return set_address(config.dns6, sizeof config.dns6, value, AF_INET6);
    if (!strcmp(key, "baidu4")) return set_address(config.baidu4, sizeof config.baidu4, value, AF_INET);
    if (!strcmp(key, "baidu6")) return set_address(config.baidu6, sizeof config.baidu6, value, AF_INET6);
    if (!strcmp(key, "zerotier_peer")) {
        if (strlen(value) != 10 || strspn(value, "0123456789abcdef") != 10) return 0;
        strcpy(config.peer, value);
        return 1;
    }
    if (!strcmp(key, "lan_tcp_port")) {
        char *end;
        unsigned long port = strtoul(value, &end, 10);
        if (end == value || *end || port < 1 || port > 65535) return 0;
        config.tcp_port = port;
        return 1;
    }
    return 0;
}

void probe_init(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) {
        if (errno != ENOENT) ++config.errors;
        return;
    }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (!strchr(line, '\n') && !feof(f)) {
            int c;
            do { c = fgetc(f); } while (c != '\n' && c != EOF);
            ++config.errors;
            continue;
        }
        char *entry = line + strspn(line, " \t");
        entry[strcspn(entry, "#\r\n")] = 0;
        size_t len = strlen(entry);
        while (len && (entry[len - 1] == ' ' || entry[len - 1] == '\t')) entry[--len] = 0;
        if (!len) continue;
        char *separator = strchr(entry, '=');
        if (!separator) {
            ++config.errors;
            continue;
        }
        *separator++ = 0;
        if (!config_value(entry, separator)) ++config.errors;
    }
    fclose(f);
    if (!config.lan[0] && config.tcp_port) ++config.errors;
}

// Commands are bounded and invoked without a shell. Only stdout is captured.
struct command {
    pid_t pid;
    int fd, code;
    size_t used;
    char output[4096];
};

static void launch(struct command *c, char *const argv[]) {
    c->pid = 0;
    c->fd = -1;
    c->code = -1;
    c->used = 0;
    c->output[0] = 0;
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) return;
    if (fcntl(fds[0], F_SETFL, O_NONBLOCK) == -1) {
        close(fds[0]);
        close(fds[1]);
        return;
    }
    posix_spawn_file_actions_t actions;
    int error = posix_spawn_file_actions_init(&actions);
    if (!error) {
        error = posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
        if (!error) error = posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
        if (!error) error = posix_spawn(&c->pid, argv[0], &actions, NULL, argv, environ);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(fds[1]);
    if (error) {
        c->pid = 0;
        close(fds[0]);
    } else {
        c->fd = fds[0];
    }
}

static void drain(struct command *c) {
    char discard[512];
    for (;;) {
        size_t room = sizeof c->output - c->used - 1;
        ssize_t n = read(c->fd, room ? c->output + c->used : discard, room ? room : sizeof discard);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        if (room) c->used += n;
    }
    c->output[c->used] = 0;
}

static void finish(struct command *commands, size_t n, int64_t deadline) {
    for (;;) {
        size_t pending = 0;
        int64_t now = monotonic_ms();
        for (size_t i = 0; i < n; ++i) {
            struct command *c = &commands[i];
            if (!c->pid) continue;
            drain(c);
            int status = 0;
            pid_t waited = waitpid(c->pid, &status, WNOHANG);
            if (waited == 0 && now >= deadline) {
                kill(c->pid, SIGKILL);
                do { waited = waitpid(c->pid, &status, 0); } while (waited < 0 && errno == EINTR);
            }
            if (waited == 0 || (waited < 0 && errno == EINTR)) {
                ++pending;
                continue;
            }
            if (waited > 0 && WIFEXITED(status)) c->code = WEXITSTATUS(status);
            drain(c);
            close(c->fd);
            c->fd = -1;
            c->pid = 0;
        }
        if (!pending) return;
        sleep_until(now + 20);
    }
}

static int ping_rtt(const struct command *c) {
    const char *time = strstr(c->output, " time=");
    double ms;
    if (c->code == 0 && time && sscanf(time, " time=%lf ms", &ms) == 1 && ms >= 0 && ms < 2000)
        return (int)(ms * 1000 + 0.5);
    // A launched BusyBox probe returns 1 for no reply, including unreachable destinations.
    return c->code == 1 ? MISS : UNKNOWN;
}

static int new_socket(const char *address, unsigned port, int type, const char *iface,
                      struct sockaddr_storage *peer, socklen_t *length) {
    memset(peer, 0, sizeof *peer);
    int family = family_of(address);
    if (family == AF_INET) {
        struct sockaddr_in *v4 = (struct sockaddr_in *)peer;
        v4->sin_family = AF_INET;
        v4->sin_port = htons(port);
        inet_pton(AF_INET, address, &v4->sin_addr);
        *length = sizeof *v4;
    } else if (family == AF_INET6) {
        struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)peer;
        v6->sin6_family = AF_INET6;
        v6->sin6_port = htons(port);
        inet_pton(AF_INET6, address, &v6->sin6_addr);
        if (IN6_IS_ADDR_LINKLOCAL(&v6->sin6_addr)) v6->sin6_scope_id = if_nametoindex(iface ? iface : LAN);
        *length = sizeof *v6;
    } else {
        errno = EINVAL;
        return -1;
    }
    int fd = socket(family, type | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd >= 0 && iface && setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, iface, strlen(iface) + 1)) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

static int tcp_lan(void) {
    struct sockaddr_storage peer;
    socklen_t length;
    int fd = new_socket(config.lan, config.tcp_port, SOCK_STREAM, LAN, &peer, &length);
    if (fd < 0) return errno == ENODEV ? MISS : UNKNOWN;
    int result = connect(fd, (struct sockaddr *)&peer, length);
    if (result < 0 && (errno == EINPROGRESS || errno == EINTR)) {
        struct pollfd poll_fd = {.fd = fd, .events = POLLOUT};
        int ready = poll_until(&poll_fd, 1, monotonic_ms() + 950), error = 0;
        socklen_t size = sizeof error;
        result = ready > 0 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0 ? 0 : -1;
    }
    close(fd);
    return result == 0 ? 0 : MISS;
}

static int read_carrier(void) {
    FILE *f = fopen("/sys/class/net/" WAN_PORT "/carrier", "r");
    if (!f) return -1;
    int state = fgetc(f);
    fclose(f);
    return state == '1' || state == '0' ? state - '0' : -1;
}

// Values are 1 reachable, 2 missed before confirmation, 0 down, and 3 unknown.
static void update_status(struct status *s, int result, int64_t now, time_t wall,
                          unsigned confirm, int64_t max_gap) {
    if (s->last && now - s->last > max_gap) s->misses = 0;
    s->last = now;
    if (result != MISS) {
        s->misses = 0;
        s->state = result >= 0 ? 1 : 3;
        if (result >= 0 && s->active) {
            struct event *e = &s->recent[(s->events - 1) % NEVENTS];
            e->ended = wall;
            e->duration = now - e->start;
            s->active = 0;
        }
        return;
    }
    if (!s->misses) {
        s->first = now;
        s->first_wall = wall;
    }
    ++s->misses;
    if (!s->active && s->misses >= confirm) {
        s->recent[s->events++ % NEVENTS] = (struct event){.start = s->first, .began = s->first_wall};
        s->active = 1;
    }
    if (s->active) {
        struct event *e = &s->recent[(s->events - 1) % NEVENTS];
        e->duration = now - e->start;
    }
    s->state = s->active ? 0 : 2;
}

static void fast_sample(void) {
    int64_t now = monotonic_ms();
    time_t wall = time(NULL);
    struct command ping[PINGS] = {0};
    char *addresses[PINGS] = {config.lan, "192.168.100.1", "223.5.5.5", "119.29.29.29",
                             "2400:3200::1", config.baidu6};
    int rtt4[2];
    int shared = second_sample_latest(rtt4);
    for (int i = config.lan[0] ? 0 : 1; i < PINGS; ++i) {
        if (shared && (i == ALI4 || i == OTHER4)) continue;
        launch(&ping[i], (char *const[]){"/bin/ping", family_of(addresses[i]) == AF_INET6 ? "-6" : "-4",
               "-I", i == LAN_ICMP ? LAN : i == MODEM ? WAN_PORT : WAN, "-c", "1",
               "-W", "1", "-w", "1", addresses[i], NULL});
    }
    int tcp = config.lan[0] && config.tcp_port ? tcp_lan() : UNKNOWN;
    finish(ping, PINGS, now + 1600);
    pthread_mutex_lock(&lock);
    for (int i = 0; i < PINGS; ++i) {
        struct ping_history *history = &data.ping[i];
        int rtt = shared && (i == ALI4 || i == OTHER4) ? rtt4[i - ALI4] : ping_rtt(&ping[i]);
        history->values[history->next] = (struct observation){now, rtt};
        history->next = (history->next + 1) % NSAMPLES;
        if (history->count < NSAMPLES) ++history->count;
        if (i == LAN_ICMP) update_status(&data.status[ICMP_LAN], rtt, now, wall, 3, 2 * FAST_INTERVAL * MS_PER_SEC);
        if (i == MODEM) data.modem_up = rtt >= 0 ? 1 : rtt == MISS ? 0 : -1;
    }
    update_status(&data.status[TCP_LAN], tcp, now, wall, 3, 2 * FAST_INTERVAL * MS_PER_SEC);
    data.carrier = read_carrier();
    data.fast_at = now;
    pthread_mutex_unlock(&lock);
}

static const char *const curl_format =
    "%{http_code} %{time_namelookup} %{time_connect} %{time_appconnect} %{time_starttransfer}\n";

static void launch_https(struct command *c, int target) {
    int v6 = target == H_ALI6 || target == H_BAIDU6 || target == H_DOMAIN6;
    int ali = target == H_ALI4 || target == H_ALI6;
    int pinned = target < H_DOMAIN4;
    const char *host = ali ? "dns.alidns.com" : "www.baidu.com";
    const char *address = ali ? (v6 ? "2400:3200::1" : "223.5.5.5") : (v6 ? config.baidu6 : config.baidu4);
    const char *url = ali ? "https://dns.alidns.com/resolve?name=example.com&type=A" : "https://www.baidu.com/";
    char resolve[128];
    snprintf(resolve, sizeof resolve, v6 ? "%s:443:[%s]" : "%s:443:%s", host, address);
    char *args[24] = {"/usr/bin/curl", "-q", v6 ? "-6" : "-4", "--noproxy", "*",
        "--interface", "if!" WAN, "-sS", "-I", "--connect-timeout", "2", "--max-time", "3",
        "-o", "/dev/null", "-w", (char *)curl_format};
    size_t n = 17;
    if (pinned) {
        args[n++] = "--resolve";
        args[n++] = resolve;
    }
    args[n] = (char *)url;
    launch(c, args);
}

static struct http_result https_result(const struct command *c, int pinned) {
    struct http_result result = {.failure = HTTP_LOCAL_ERROR, .code = -1, .phase = {-1, -1, -1, -1}};
    double dns, tcp, tls, response;
    int code;
    if (sscanf(c->output, "%d %lf %lf %lf %lf", &code, &dns, &tcp, &tls, &response) != 5)
        return result;
    result.code = code > 0 ? code : -1;
    if (!pinned && dns > 0) result.phase[0] = dns;
    if (tcp > 0 && tcp >= dns) result.phase[1] = tcp - dns;
    if (tls > 0 && tls >= tcp) result.phase[2] = tls - tcp;
    if (response > 0 && response >= tls) result.phase[3] = response - tls;
    if (c->code == 0 && code == 200) result.failure = HTTP_OK;
    else if (code > 0) result.failure = HTTP_RESPONSE;
    else if (c->code == 6) result.failure = HTTP_DNS;
    else if (c->code == 7 || c->code == 45) result.failure = HTTP_TCP;
    else if (c->code == 35 || c->code == 51 || c->code == 60) result.failure = HTTP_TLS;
    else if (c->code == 28) result.failure = tls > 0 ? HTTP_RESPONSE : tcp > 0 ? HTTP_TLS :
                                        !pinned && dns == 0 ? HTTP_DNS : HTTP_TCP;
    else if (tls > 0) result.failure = HTTP_RESPONSE;
    return result;
}

static void lan_dns_address(int family, char out[INET6_ADDRSTRLEN]) {
    struct ifaddrs *interfaces;
    if (getifaddrs(&interfaces) != 0) return;
    int priority = 0;
    for (struct ifaddrs *a = interfaces; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != family || strcmp(a->ifa_name, LAN)) continue;
        if (family == AF_INET) {
            inet_ntop(AF_INET, &((struct sockaddr_in *)a->ifa_addr)->sin_addr, out, INET6_ADDRSTRLEN);
            break;
        }
        const struct in6_addr *ip = &((struct sockaddr_in6 *)a->ifa_addr)->sin6_addr;
        int score = (ip->s6_addr[0] & 0xfe) == 0xfc ? 3 : IN6_IS_ADDR_LINKLOCAL(ip) ? 1 : 2;
        if (score <= priority) continue;
        inet_ntop(AF_INET6, ip, out, INET6_ADDRSTRLEN);
        priority = score;
    }
    freeifaddrs(interfaces);
}

static void resolver_address(char out[INET6_ADDRSTRLEN], int family, const struct command *uci) {
    const char *override = family == AF_INET ? config.dns4 : config.dns6;
    if (*override) {
        strcpy(out, override);
        return;
    }
    char value[128];
    if (uci->code == 0) {
        for (const char *p = uci->output; sscanf(p, " %127s", value) == 1; ) {
            p += strspn(p, " \n\r\t") + strlen(value);
            char *address = value;
            if (family == AF_INET) {
                if (strncmp(value, "6,", 2)) continue;
                address += 2;
                address[strcspn(address, ",")] = 0;
            }
            if (family_of(address) != family) continue;
            strcpy(out, address);
            return;
        }
    }
    lan_dns_address(family, out);
}

struct dns_query {
    int fd;
    unsigned char packet[31];
    int64_t started;
    struct dns_result result;
};

static unsigned dns_u16(const unsigned char *p) {
    return ((unsigned)p[0] << 8) | p[1];
}

static size_t skip_dns_name(const unsigned char *p, size_t len, size_t pos) {
    while (pos < len) {
        unsigned size = p[pos++];
        if (!size) return pos;
        if ((size & 0xc0) == 0xc0) {
            if (pos >= len || (((size & 63) << 8) | p[pos]) >= len) return 0;
            return pos + 1;
        }
        if (size > 63 || pos + size > len) return 0;
        pos += size;
    }
    return 0;
}

static void decode_dns(struct dns_query *q, const unsigned char *p, size_t len) {
    if (len < sizeof q->packet || memcmp(p, q->packet, 2) || (p[2] & 0xf8) != 0x80 ||
        dns_u16(p + 4) != 1 || memcmp(p + 12, q->packet + 12, sizeof q->packet - 12)) return;
    q->result.elapsed = monotonic_ms() - q->started;
    q->result.rcode = p[3] & 15;
    q->result.failure = DNS_RESPONSE_ERROR;
    if ((p[2] & 2) || q->result.rcode) return;
    unsigned qtype = dns_u16(q->packet + sizeof q->packet - 4);
    size_t pos = sizeof q->packet;
    for (unsigned i = 0; i < dns_u16(p + 6); ++i) {
        pos = skip_dns_name(p, len, pos);
        if (!pos || len - pos < 10) return;
        unsigned type = dns_u16(p + pos), class = dns_u16(p + pos + 2), length = dns_u16(p + pos + 8);
        pos += 10;
        if (length > len - pos) return;
        if (class == 1 && type == qtype && length == (qtype == 1 ? 4 : 16)) {
            q->result.failure = DNS_OK;
            return;
        }
        pos += length;
    }
    q->result.failure = DNS_NO_ANSWER;
}

static void start_dns(struct dns_query *q, const char *address, int type) {
    const unsigned char template[] = {0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0,
        3, 'w', 'w', 'w', 5, 'b', 'a', 'i', 'd', 'u', 3, 'c', 'o', 'm', 0, 0, 0, 0, 1};
    _Static_assert(sizeof template == sizeof q->packet, "DNS query storage");
    // Keep query and response question lengths identical.
    memcpy(q->packet, template, sizeof template);
    q->started = monotonic_ms();
    unsigned id = (unsigned)(q->started ^ getpid() ^ type ^ (family_of(address) << 11));
    q->packet[0] = id >> 8;
    q->packet[1] = id;
    q->packet[sizeof template - 3] = type;
    q->result = (struct dns_result){DNS_LOCAL_ERROR, -1, -1};
    struct sockaddr_storage peer;
    socklen_t length;
    q->fd = new_socket(address, 53, SOCK_DGRAM, NULL, &peer, &length);
    if (q->fd < 0) return;
    if (connect(q->fd, (struct sockaddr *)&peer, length) == 0 &&
        send(q->fd, q->packet, sizeof template, 0) == sizeof template) {
        q->result.failure = DNS_TIMEOUT;
        return;
    }
    if (errno == ENETUNREACH || errno == EHOSTUNREACH || errno == ECONNREFUSED)
        q->result.failure = DNS_TIMEOUT;
    close(q->fd);
    q->fd = -1;
}

static void finish_dns(struct dns_query *queries, size_t n, int64_t deadline) {
    struct pollfd fds[4];
    for (size_t i = 0; i < n; ++i) fds[i] = (struct pollfd){.fd = queries[i].fd, .events = POLLIN};
    for (;;) {
        if (poll_until(fds, n, deadline) <= 0) break;
        int pending = 0;
        for (size_t i = 0; i < n; ++i) {
            struct dns_query *q = &queries[i];
            if (fds[i].revents & POLLIN) {
                unsigned char answer[4096];
                ssize_t size = recv(q->fd, answer, sizeof answer, 0);
                if (size > 0) decode_dns(q, answer, size);
            }
            if (q->result.elapsed >= 0 || (fds[i].revents & (POLLERR | POLLHUP | POLLNVAL))) fds[i].fd = -1;
            pending += fds[i].fd >= 0;
        }
        if (!pending) break;
    }
    for (size_t i = 0; i < n; ++i) if (queries[i].fd >= 0) close(queries[i].fd);
}

static const char *json_value(const struct command *c, const char *key) {
    if (c->code != 0) return "";
    const char *text = strstr(c->output, key);
    if (!text) return "";
    text += strlen(key);
    text += strspn(text, " \t");
    if (*text++ != ':') return "";
    return text + strspn(text, " \r\n\t");
}

static int json_up(const struct command *c) {
    const char *value = json_value(c, "\"up\"");
    if (!strncmp(value, "true", 4)) return 1;
    if (!strncmp(value, "false", 5)) return 0;
    return -1;
}

static int json_uptime(const struct command *c) {
    int value;
    return sscanf(json_value(c, "\"uptime\""), "%d", &value) == 1 && value >= 0 ? value : -1;
}

static int has_prefix(const struct command *c) {
    const char *value = json_value(c, "\"ipv6-prefix\"");
    if (*value++ != '[') return json_up(c) == 0 ? 0 : -1;
    return value[strspn(value, " \r\n\t")] == '{';
}

static int route_exists(const struct command *c) {
    return c->code == 0 ? strstr(c->output, "default") != NULL : -1;
}

static int peer_status(struct command *peers, int *latency) {
    if (!config.peer[0] || peers->code != 0) return -1;
    char *save;
    for (char *line = strtok_r(peers->output, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char id[11], link[16];
        int ms;
        if (sscanf(line, "%10s %*s %*s %d %15s", id, &ms, link) != 3 || strcmp(id, config.peer)) continue;
        *latency = ms;
        if (!strcmp(link, "DIRECT")) return 1;
        if (!strcmp(link, "RELAY")) return 2;
        return 0;
    }
    return 0;
}

static int combine_https(struct http_result a, struct http_result b) {
    if (a.failure == HTTP_OK || b.failure == HTTP_OK) return 0;
    if (a.failure == HTTP_LOCAL_ERROR || b.failure == HTTP_LOCAL_ERROR) return UNKNOWN;
    return MISS;
}

static int combine_dns(struct dns_result a, struct dns_result b) {
    if (a.failure == DNS_LOCAL_ERROR || b.failure == DNS_LOCAL_ERROR) return UNKNOWN;
    return a.failure == DNS_OK && b.failure == DNS_OK ? 0 : MISS;
}

static void slow_sample(void) {
    enum { WAN_STATUS = HTTPS, WAN6_STATUS, ROUTE4, ROUTE6, UCI4, UCI6, PEERS, COMMANDS };
    int64_t now = monotonic_ms();
    time_t wall = time(NULL);
    struct command jobs[COMMANDS] = {0};
    for (int i = 0; i < HTTPS; ++i) launch_https(&jobs[i], i);
    launch(&jobs[WAN_STATUS], (char *const[]){"/bin/ubus", "-t", "2", "call", "network.interface.wan", "status", NULL});
    launch(&jobs[WAN6_STATUS], (char *const[]){"/bin/ubus", "-t", "2", "call", "network.interface.wan_6", "status", NULL});
    launch(&jobs[ROUTE4], (char *const[]){"/usr/sbin/ip", "-4", "route", "show", "default", "dev", WAN, NULL});
    launch(&jobs[ROUTE6], (char *const[]){"/usr/sbin/ip", "-6", "route", "show", "default", "dev", WAN, NULL});
    launch(&jobs[UCI4], (char *const[]){"/sbin/uci", "-q", "get", "dhcp.lan.dhcp_option", NULL});
    launch(&jobs[UCI6], (char *const[]){"/sbin/uci", "-q", "get", "dhcp.lan.dns", NULL});
    if (config.peer[0]) launch(&jobs[PEERS], (char *const[]){"/usr/bin/zerotier-cli", "peers", NULL});
    finish(jobs + UCI4, 2, now + 700);
    char dns4[INET6_ADDRSTRLEN] = "", dns6[INET6_ADDRSTRLEN] = "";
    resolver_address(dns4, AF_INET, &jobs[UCI4]);
    resolver_address(dns6, AF_INET6, &jobs[UCI6]);
    struct dns_query queries[4] = {0};
    for (int i = 0; i < 4; ++i) start_dns(&queries[i], i < 2 ? dns4 : dns6, i % 2 ? 28 : 1);
    finish_dns(queries, 4, monotonic_ms() + 1200);
    finish(jobs, COMMANDS, now + 3900);

    pthread_mutex_lock(&lock);
    for (int i = 0; i < HTTPS; ++i) data.http[i] = https_result(&jobs[i], i < H_DOMAIN4);
    for (int i = 0; i < 4; ++i) data.dns[i / 2][i % 2] = queries[i].result;
    int pppoe = json_up(&jobs[WAN_STATUS]), uptime = json_uptime(&jobs[WAN_STATUS]);
    const struct status *old = &data.status[PPPOE];
    if (pppoe == 1 && old->last && (old->state == 0 ||
        (data.pppoe_uptime >= 0 && uptime >= 0 && uptime < data.pppoe_uptime))) ++data.reconnects;
    data.pppoe_uptime = uptime;
    data.route4 = route_exists(&jobs[ROUTE4]);
    data.route6 = route_exists(&jobs[ROUTE6]);
    data.prefix6 = has_prefix(&jobs[WAN6_STATUS]);
    data.peer_latency = -1;
    data.peer_mode = peer_status(&jobs[PEERS], &data.peer_latency);
    int results[] = {
        combine_https(data.http[H_ALI4], data.http[H_BAIDU4]),
        combine_https(data.http[H_ALI6], data.http[H_BAIDU6]),
        combine_dns(data.dns[0][0], data.dns[0][1]),
        combine_dns(data.dns[1][0], data.dns[1][1]),
        pppoe < 0 ? UNKNOWN : pppoe ? 0 : MISS,
    };
    for (int i = IPV4; i < CHECKS; ++i)
        update_status(&data.status[i], results[i - IPV4], now, wall, i == PPPOE ? 1 : 3,
                      2 * SLOW_INTERVAL * MS_PER_SEC);
    data.slow_at = now;
    pthread_mutex_unlock(&lock);
}

static void *worker(void *argument) {
    int fast = argument != NULL;
    int step = (fast ? FAST_INTERVAL : SLOW_INTERVAL) * MS_PER_SEC;
    int64_t next = monotonic_ms();
    for (;;) {
        if (fast) fast_sample();
        else slow_sample();
        int64_t now = monotonic_ms();
        do { next += step; } while (next <= now);
        sleep_until(next);
    }
    return NULL;
}

int probe_start(void) {
    pthread_t fast, slow;
    if (pthread_create(&fast, NULL, worker, &data) != 0) return 0;
    if (pthread_create(&slow, NULL, worker, NULL) != 0) return 0;
    pthread_detach(fast);
    pthread_detach(slow);
    return 1;
}

void probe_once(void) {
    fast_sample();
    slow_sample();
}

void probe_push_ok(void) {
    pthread_mutex_lock(&lock);
    data.last_push = time(NULL);
    pthread_mutex_unlock(&lock);
}

enum { LAN_CONFIGURED, CONFIG_ERRORS, LAST_PUSH, LINK, STATE, SAMPLES, LOSS, MEDIAN, MAX_RTT,
       JITTER, HTTPS_STAGE, HTTPS_CODE, HTTPS_PHASE, DNS_STATUS, DNS_RCODE, DNS_DURATION,
       OUTAGES, OUTAGE_START, OUTAGE_END, OUTAGE_DURATION, RECONNECTS, PPPOE_UPTIME,
       PEER_MODE, PEER_LATENCY, METRICS };

static const char *const metric_names[METRICS] = {
    "lan_configured", "config_errors", "last_push_success_timestamp_seconds", "link_up", "state",
    "ping_samples", "ping_loss_ratio", "ping_rtt_median_seconds", "ping_rtt_max_seconds",
    "ping_rtt_change_seconds", "https_stage", "https_status_code", "https_phase_seconds",
    "dns_status", "dns_rcode", "dns_duration_seconds", "outages_total", "outage_start_timestamp_seconds",
    "outage_end_timestamp_seconds", "outage_duration_seconds", "pppoe_reconnects_total",
    "pppoe_uptime_seconds", "zerotier_peer_mode", "zerotier_peer_latency_seconds"
};
static const char *const metric_help[METRICS] = {
    "One when a LAN probe target is configured.", "Invalid entries in the probe configuration.",
    "AX18 Unix timestamp of the last acknowledged push.", "Latest interface or path prerequisite state.",
    "Health state: 0 down, 1 reachable, 2 missed before confirmation, 3 unknown.",
    "Conclusive ICMP samples in the last 60 seconds.", "ICMP loss fraction in the last 60 seconds.",
    "Median successful RTT in the last 60 seconds.", "Maximum successful RTT in the last 60 seconds.",
    "Largest change between consecutive successful RTTs in the last 60 seconds.",
    "HTTPS result: 0 OK, 1 DNS, 2 TCP, 3 TLS, 4 HTTP, 5 local probe error.",
    "Latest HTTP status code when a response was received.", "Duration of a completed HTTPS phase.",
    "DNS result: 0 OK, 1 timeout or unreachable, 2 response error, 3 no answer, 4 local probe error.",
    "Latest DNS response code.", "Time until a DNS response was received.",
    "Confirmed outage episodes since monitor startup.", "Unix timestamp of first failure in a retained outage.",
    "Unix timestamp of the first successful probe after an outage, zero while open.",
    "Observed outage duration, updated while failures continue.", "Observed PPPoE reconnections since monitor startup.",
    "Current netifd PPPoE session age.", "ZeroTier peer state: 0 no path, 1 direct, 2 relay.",
    "Latest latency estimate for the configured ZeroTier peer."
};

typedef void (*write_metric)(const char *, ...);

struct metric_sample { int id; double value; char labels[64]; };
#define MAX_SAMPLES (CHECKS * (2 + 3 * NEVENTS) + PINGS * 5 + HTTPS * 6 + 2 * 2 * 3 + 12)
struct metric_samples { struct metric_sample values[MAX_SAMPLES]; size_t count; };

static void metric(struct metric_samples *series, int id, const char *labels, double value) {
    if (value < 0) return;
    struct metric_sample *sample = &series->values[series->count++];
    sample->id = id;
    sample->value = value;
    strcpy(sample->labels, labels);
}

static void labeled(struct metric_samples *series, int id, const char *key, const char *label, double value) {
    char labels[64];
    snprintf(labels, sizeof labels, "{%s=\"%s\"}", key, label);
    metric(series, id, labels, value);
}

static int compare_rtt(const void *a, const void *b) {
    return *(const int *)a - *(const int *)b;
}

static void emit_ping(struct metric_samples *series, int target, int64_t now) {
    const struct ping_history *h = &data.ping[target];
    int received[NSAMPLES], n = 0, lost = 0, max_change = -1;
    struct observation previous = {.us = UNKNOWN};
    for (unsigned j = 0; j < h->count; ++j) {
        struct observation current = h->values[(h->next + NSAMPLES - h->count + j) % NSAMPLES];
        if (now - current.at >= WINDOW * MS_PER_SEC) continue;
        if (current.us == MISS) ++lost;
        if (current.us >= 0) {
            received[n++] = current.us;
            if (previous.us >= 0 && current.at - previous.at <= 2 * FAST_INTERVAL * MS_PER_SEC) {
                int change = abs(current.us - previous.us);
                if (change > max_change) max_change = change;
            }
        }
        previous = current;
    }
    const char *name = ping_names[target];
    labeled(series, SAMPLES, "target", name, n + lost);
    if (n + lost) labeled(series, LOSS, "target", name, (double)lost / (n + lost));
    if (!n) return;
    qsort(received, n, sizeof received[0], compare_rtt);
    double median = (received[(n - 1) / 2] + received[n / 2]) / 2000000.0;
    labeled(series, MEDIAN, "target", name, median);
    labeled(series, MAX_RTT, "target", name, received[n - 1] / 1000000.0);
    labeled(series, JITTER, "target", name, max_change / 1000000.0);
}

static void emit_status(struct metric_samples *series, int check, int64_t now) {
    if ((check == ICMP_LAN && !config.lan[0]) ||
        (check == TCP_LAN && (!config.lan[0] || !config.tcp_port))) return;
    const struct status *s = &data.status[check];
    const char *name = check_names[check];
    int max_age = (check < IPV4 ? FAST_INTERVAL : SLOW_INTERVAL) * 2 * MS_PER_SEC;
    labeled(series, STATE, "check", name, s->last && now - s->last <= max_age ? s->state : 3);
    labeled(series, OUTAGES, "check", name, s->events);
    for (unsigned slot = 0; slot < s->events && slot < NEVENTS; ++slot) {
        const struct event *event = &s->recent[(s->events - 1 - slot) % NEVENTS];
        char labels[64];
        snprintf(labels, sizeof labels, "{check=\"%s\",slot=\"%u\"}", name, slot);
        metric(series, OUTAGE_START, labels, event->began);
        metric(series, OUTAGE_END, labels, event->ended);
        metric(series, OUTAGE_DURATION, labels, event->duration / 1000.0);
    }
}

static void snapshot_metrics(struct metric_samples *series) {
    pthread_mutex_lock(&lock);
    int64_t now = monotonic_ms();
    metric(series, LAN_CONFIGURED, "", config.lan[0] != 0);
    metric(series, CONFIG_ERRORS, "", config.errors);
    metric(series, LAST_PUSH, "", data.last_push);
    for (int i = 0; i < CHECKS; ++i) emit_status(series, i, now);
    if (data.fast_at && now - data.fast_at <= 2 * FAST_INTERVAL * MS_PER_SEC) {
        labeled(series, LINK, "link", "wan_carrier", data.carrier);
        labeled(series, LINK, "link", "modem", data.modem_up);
    }
    for (int i = config.lan[0] ? 0 : 1; i < PINGS; ++i) emit_ping(series, i, now);
    metric(series, RECONNECTS, "", data.reconnects);
    if (data.slow_at && now - data.slow_at <= 2 * SLOW_INTERVAL * MS_PER_SEC) {
        labeled(series, LINK, "link", "ipv4_default", data.route4);
        labeled(series, LINK, "link", "ipv6_default", data.route6);
        labeled(series, LINK, "link", "ipv6_prefix", data.prefix6);
        metric(series, PPPOE_UPTIME, "", data.pppoe_uptime);
        metric(series, PEER_MODE, "", data.peer_mode);
        metric(series, PEER_LATENCY, "", data.peer_latency / 1000.0);
        for (int i = 0; i < HTTPS; ++i) {
            const struct http_result *http = &data.http[i];
            const char *name = http_names[i];
            labeled(series, HTTPS_STAGE, "target", name, http->failure);
            labeled(series, HTTPS_CODE, "target", name, http->code);
            for (int phase = 0; phase < 4; ++phase) {
                char labels[64];
                snprintf(labels, sizeof labels, "{target=\"%s\",phase=\"%s\"}", name, phase_names[phase]);
                metric(series, HTTPS_PHASE, labels, http->phase[phase]);
            }
        }
        for (int i = 0; i < 2; ++i) for (int type = 0; type < 2; ++type) {
            struct dns_result dns = data.dns[i][type];
            char labels[64];
            snprintf(labels, sizeof labels, "{resolver=\"ipv%d\",type=\"%s\"}", i == 0 ? 4 : 6, dns_names[type]);
            metric(series, DNS_STATUS, labels, dns.failure);
            metric(series, DNS_RCODE, labels, dns.rcode);
            metric(series, DNS_DURATION, labels, dns.elapsed / 1000.0);
        }
    }
    pthread_mutex_unlock(&lock);
}

void probe_emit(write_metric emit) {
    struct metric_samples series = {0};
    snapshot_metrics(&series);
    for (int i = 0; i < METRICS; ++i) {
        const char *name = metric_names[i];
        int header = 0;
        for (size_t j = 0; j < series.count; ++j) {
            const struct metric_sample *sample = &series.values[j];
            if (sample->id != i) continue;
            if (!header) {
                emit("# HELP router_net_%s %s\n# TYPE router_net_%s %s\n", name, metric_help[i], name,
                     i == OUTAGES || i == RECONNECTS ? "counter" : "gauge");
                header = 1;
            }
            emit("router_net_%s%s %.6f\n", name, sample->labels, sample->value);
        }
    }
}
