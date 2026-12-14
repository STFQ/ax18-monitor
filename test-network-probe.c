// Run this executable on the AX18. It replays probe results without sending traffic.
#include "network_probe.c"
#include <assert.h>
#include <stdarg.h>
#include <sys/time.h>

static volatile sig_atomic_t alarm_seen;

static void note_alarm(int signal_number) {
    (void)signal_number;
    alarm_seen = 1;
}

static void interrupted_deadline(void) {
    struct sigaction action = {.sa_handler = note_alarm};
    sigemptyset(&action.sa_mask);
    assert(sigaction(SIGALRM, &action, NULL) == 0);
    struct itimerval timer = {.it_value = {.tv_usec = 20000}};
    assert(setitimer(ITIMER_REAL, &timer, NULL) == 0);
    int64_t end = monotonic_ms() + 100;
    assert(poll_until(NULL, 0, end) == 0);
    assert(alarm_seen && monotonic_ms() >= end);
}

static void outage_replay(void) {
    struct status s = {0};
    update_status(&s, MISS, 1000, 100, 3, 6000);
    assert(s.state == 2 && s.events == 0);
    update_status(&s, 4500, 4000, 103, 3, 6000);
    assert(s.state == 1 && s.events == 0);
    update_status(&s, MISS, 7000, 106, 3, 6000);
    update_status(&s, MISS, 10000, 109, 3, 6000);
    update_status(&s, MISS, 13000, 112, 3, 6000);
    assert(s.state == 0 && s.events == 1 && s.recent[0].began == 106);
    update_status(&s, UNKNOWN, 16000, 115, 3, 6000);
    assert(s.state == 3 && s.recent[0].ended == 0 && s.recent[0].duration == 6000);
    update_status(&s, 2000, 19000, 118, 3, 6000);
    assert(s.state == 1 && s.recent[0].ended == 118 && s.recent[0].duration == 12000);
    update_status(&s, MISS, 22000, 121, 3, 6000);
    update_status(&s, MISS, 31000, 130, 3, 6000);
    update_status(&s, MISS, 34000, 133, 3, 6000);
    assert(s.state == 2 && s.events == 1);
}

static void https_replay(void) {
    struct command c = {.code = 0, .output = "200 0.010 0.020 0.060 0.090\n"};
    struct http_result ok = https_result(&c, 0);
    assert(ok.failure == HTTP_OK && ok.phase[2] > 0.039 && ok.phase[2] < 0.041);
    c.code = 28;
    strcpy(c.output, "000 0.000 0.000 0.000 0.000\n");
    struct http_result fail = https_result(&c, 1);
    assert(fail.failure == HTTP_TCP && combine_https(ok, fail) == 0);
    assert(combine_https(fail, fail) == MISS);
    assert(https_result(&c, 0).failure == HTTP_DNS);
    c.code = 60;
    strcpy(c.output, "000 0.000 0.020 0.000 0.000\n");
    assert(https_result(&c, 1).failure == HTTP_TLS);
    c.code = 0;
    strcpy(c.output, "503 0.000 0.020 0.060 0.090\n");
    assert(https_result(&c, 1).failure == HTTP_RESPONSE);
}

static void dns_replay(void) {
    struct dns_query q = {.started = monotonic_ms(), .result = {DNS_TIMEOUT, -1, -1},
        .packet = {0, 5, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0,
                   3, 'w', 'w', 'w', 5, 'b', 'a', 'i', 'd', 'u', 3, 'c', 'o', 'm', 0, 0, 1, 0, 1}};
    unsigned char response[47];
    memcpy(response, q.packet, sizeof q.packet);
    const unsigned char rr[] = {0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 192, 0, 2, 1};
    memcpy(response + sizeof q.packet, rr, sizeof rr);
    response[2] = 0x81;
    response[3] = 0x80;
    response[7] = 1;
    decode_dns(&q, response, sizeof response);
    assert(q.result.failure == DNS_OK && q.result.rcode == 0);
    response[3] = 0x83;
    decode_dns(&q, response, sizeof response);
    assert(q.result.failure == DNS_RESPONSE_ERROR && q.result.rcode == 3);
    response[3] = 0x80;
    decode_dns(&q, response, sizeof response - 1);
    assert(q.result.failure == DNS_RESPONSE_ERROR);
    response[7] = 0;
    decode_dns(&q, response, sizeof q.packet);
    assert(q.result.failure == DNS_NO_ANSWER);
}

static void write_sample(const char *format, ...) {
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
}

static void emit_test_sample(void) {
    int64_t now = monotonic_ms();
    time_t wall = time(NULL);
    strcpy(config.lan, "192.0.2.20");
    config.tcp_port = 443;
    data.fast_at = data.slow_at = now;
    for (int check = 0; check < CHECKS; ++check) {
        for (int event = 0; event < NEVENTS + 1; ++event) {
            update_status(&data.status[check], MISS, now, wall, 1, 6000);
            update_status(&data.status[check], 0, now + 3000, wall + 3, 1, 6000);
        }
    }
    for (int p = 0; p < PINGS; ++p) {
        data.ping[p].values[0] = (struct observation){now - 3000, 2000};
        data.ping[p].values[1] = (struct observation){now, 8000};
        data.ping[p].count = data.ping[p].next = 2;
    }
    probe_emit(write_sample);
}

int main(int argc, char **argv) {
    (void)argv;
    interrupted_deadline();
    outage_replay();
    https_replay();
    dns_replay();
    if (argc > 1) emit_test_sample();
    else puts("PASS: interrupted I/O deadline, outage confirmation, recovery, HTTPS stages, DNS responses");
}
