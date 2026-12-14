// AX18 / QWRT. Outbound only. Fixed-size batches and in-memory history.
#define _GNU_SOURCE
#include "network_probe.h"
#include "second_sample.h"
#include <sys/socket.h>
#include <arpa/inet.h>
#include <sys/statvfs.h>
#include <time.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#define ZT_IF "ztkserq2ys"
#define SOURCE "10.147.20.97"
#define TARGET "10.147.20.205"
#define PORT 19897
static char payload[49152];
static size_t used_bytes;
static int overflow;
static void emit(const char *format,...) __attribute__((format(printf,1,2)));
static void emit(const char *format,...) {
    size_t room=sizeof payload-used_bytes;
    va_list args;
    va_start(args,format);
    int n=vsnprintf(payload+used_bytes,room,format,args);
    va_end(args);
    if(n<0||(size_t)n>=room) overflow=1;
    else used_bytes+=(size_t)n;
}
#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>
#include <inttypes.h>
#include <errno.h>
#ifndef ROOT
#define ROOT ""
#endif
typedef uint64_t U;
static int errors;
static FILE *open_read(const char *path) {
    FILE *f = fopen(path,"r");
    if (!f) {++errors;}
    return f;
}
static void header(const char *name,const char *help,const char *kind) {
    emit("# HELP %s %s\n# TYPE %s %s\n",name,help,name,kind);
}
static void gauge(const char *name,const char *help, U value) {
    header(name,help,"gauge");
    emit("%s %" PRIu64 "\n",name,value);
}
static int one(const char *path, U *value) {
    FILE *f = open_read(path);
    if (!f) return 0;
    int ok=fscanf(f,"%" SCNu64,value)==1;
    fclose(f);
    if (!ok) ++errors;
    return ok;
}
static int nums(char *p,U *values,int n) {
    for(int i=0;i<n;i++) {
        char *end; errno=0;
        values[i]=strtoull(p,&end,10);
        if (end==p || errno) {++errors; return 0;}
        p=end;
    }
    return 1;
}
static void system_values(void) {
    const char *keys[]={"MemTotal","MemAvailable","SUnreclaim"};
    const char *names[]={"total","available","slab_unreclaimable"};
    char line[512],key[48],name[96]; U v;
    FILE *f=open_read(ROOT "/proc/uptime");
    if (f) {
        if (fscanf(f,"%47[0-9.]",key)==1) {
            header("router_uptime_seconds","Seconds since boot.","gauge");
            emit("router_uptime_seconds %s\n",key);
        } else ++errors;
        fclose(f);
    }
    f=open_read(ROOT "/proc/meminfo");
    if (f) {
        while(fgets(line,sizeof line,f)) {
            if(sscanf(line,"%47[^:]: %" SCNu64,key,&v)!=2) continue;
            for(int i=0;i<3;i++) if(!strcmp(keys[i],key)) {
                snprintf(name,sizeof name,"router_memory_%s_bytes",names[i]);
                gauge(name,"Linux memory statistic in bytes.",v*1024);
            }
        }
        fclose(f);
    }
    f=open_read(ROOT "/proc/loadavg");
    if(f) {
        const int windows[]={1,5,15};
        for(int i=0;i<3;i++) {
            if(fscanf(f," %47[0-9.]",key)!=1) {++errors;break;}
            snprintf(name,sizeof name,"node_load%d",windows[i]);
            header(name,"Linux load average.","gauge");
            emit("%s %s\n",name,key);
        }
        fclose(f);
    }
    if(one(ROOT "/proc/sys/net/netfilter/nf_conntrack_count",&v))
        gauge("node_nf_conntrack_entries","Current connection tracking entries.",v);
    if(one(ROOT "/proc/sys/net/netfilter/nf_conntrack_max",&v))
        gauge("node_nf_conntrack_entries_limit","Maximum connection tracking entries.",v);
}
static void cpus(void) {
    FILE *f=open_read(ROOT "/proc/stat");
    if (!f) return;
    const char *modes[]={"user","nice","system","idle","iowait","irq","softirq","steal"};
    char line[512]; U ticks[8];
    /* The target kernel reports AT_CLKTCK=100. Use the same clock for replay. */
#ifdef REPLAY
    long hz=100;
#else
    long hz=sysconf(_SC_CLK_TCK);
#endif
    if(hz!=100) {++errors;fclose(f);return;}
    header("node_cpu_seconds_total","CPU seconds by core and mode.","counter");
    while(fgets(line,sizeof line,f)) {
        if(strncmp(line,"cpu",3)) break;
        if(line[3]<'0'||line[3]>'9') continue;
        char *p; unsigned long c=strtoul(line+3,&p,10);
        if(!nums(p,ticks,8)) continue;
        for(int i=0;i<8;i++) emit("node_cpu_seconds_total{cpu=\"%lu\",mode=\"%s\"} %" PRIu64 ".%02" PRIu64 "\n",c,modes[i],ticks[i]/100,ticks[i]%100);
    }
    fclose(f);
}
static void interfaces(void) {
    const char *ids[]={"eth0","eth1","eth2","eth3","br-lan","pppoe-wan","zerotier"};
    const char *kind[]={"bytes","packets","errs","drop"};
    U data[7][16];int used[7]={0};
    char line[640],id[32],metric[96];
    FILE *f=open_read(ROOT "/proc/net/dev");
    if(!f) return;
    while(fgets(line,sizeof line,f)) {
        char *p=strchr(line,':');
        if(!p||sscanf(line," %31[^:]:",id)!=1) continue;
        for(int j=0;j<7;j++) if(!strcmp(ids[j],id)||(j==6&&!strcmp(id,ZT_IF))) {
            if(used[j]) {++errors;break;}
            used[j]=nums(p+1,data[j],16);break;
        }
    }
    fclose(f);
    for(int dir=0;dir<2;dir++) for(int k=0;k<4;k++) {
        snprintf(metric,sizeof metric,"node_network_%s_%s_total",dir?"transmit":"receive",kind[k]);
        header(metric,"Interface cumulative statistic.","counter");
        for(int j=0;j<7;j++) if(used[j])
            emit("%s{device=\"%s\"} %" PRIu64 "\n",metric,ids[j],data[j][8*dir+k]);
    }
}
static void hardware(void) {
    char path[192];U v;
    header("router_thermal_zone_temperature_celsius","Temperature by sensor in degrees Celsius.","gauge");
    for(int i=0;i<7;i++) {
        snprintf(path,sizeof path,ROOT "/sys/class/thermal/thermal_zone%d/temp",i);
        if(one(path,&v)) emit("router_thermal_zone_temperature_celsius{zone=\"%d\"} %" PRIu64 ".%03" PRIu64 "\n",i,v/1000,v%1000);
    }
    const char *fields[]={"accelerated_count","tcp_accelerated_count","udp_accelerated_count","pending_accel_count"};
    const char *names[]={"router_nss_accelerated_connections","router_nss_transport_accelerated_connections","router_nss_transport_accelerated_connections","router_nss_pending_accelerations"};
    for(int k=0;k<4;k++) {
        if(k!=2) header(names[k],"Qualcomm ECM NSS connection gauge.","gauge");
        for(int af=4;af<=6;af+=2) {
            snprintf(path,sizeof path,ROOT "/sys/kernel/debug/ecm/ecm_nss_ipv%d/%s",af,fields[k]);
            if(!one(path,&v)) continue;
            emit("%s{family=\"ipv%d\"%s} %" PRIu64 "\n",names[k],af,k==1?",protocol=\"tcp\"":k==2?",protocol=\"udp\"":"",v);
        }
    }
}
static void extra(void) {
    U v;char path[128];struct statvfs st;
    header("router_cpu_frequency_hertz","Core frequency in Hz.","gauge");
    for(int i=0;i<4;i++) {
        snprintf(path,sizeof path,ROOT "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq",i);
        if(one(path,&v)) emit("router_cpu_frequency_hertz{cpu=\"%d\"} %" PRIu64 "\n",i,v*1000);
    }
    if(statvfs(ROOT "/overlay",&st)==0) {
        gauge("router_overlay_size_bytes","Writable filesystem size.",(U)st.f_blocks*st.f_frsize);
        gauge("router_overlay_avail_bytes","Writable filesystem available.",(U)st.f_bavail*st.f_frsize);
    } else ++errors;
}
static int collect(void) {
    struct timespec a,b;
    clock_gettime(CLOCK_MONOTONIC,&a);
    used_bytes=0; errors=overflow=0;
    system_values(); cpus(); interfaces(); hardware(); extra();
    clock_gettime(CLOCK_MONOTONIC,&b);
    long long us=(b.tv_sec-a.tv_sec)*1000000LL+(b.tv_nsec-a.tv_nsec)/1000;
    gauge("router_collector_errors","Read errors during last sample.",errors);
    header("router_collector_duration_seconds","Elapsed collection time.","gauge");
    emit("router_collector_duration_seconds %lld.%06lld\n",us/1000000,us%1000000);
    probe_emit(emit);
    return !overflow;
}
#define PUSH_TIMEOUT_MS 2000

static int socket_ready(int fd, short events, int64_t deadline) {
    struct pollfd fds = {.fd = fd, .events = events};
    return poll_until(&fds, 1, deadline) > 0;
}

static int connect_ready(int fd, const struct sockaddr_in *dst) {
    if (connect(fd, (const struct sockaddr *)dst, sizeof *dst) == 0) return 1;
    if (errno != EINPROGRESS && errno != EINTR) return 0;
    int error;
    socklen_t size = sizeof error;
    return socket_ready(fd, POLLOUT, monotonic_ms() + PUSH_TIMEOUT_MS) &&
           getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0;
}

static int send_all(int fd, const char *p, size_t n, int64_t deadline) {
    while (n && monotonic_ms() < deadline) {
        ssize_t sent = send(fd, p, n, MSG_NOSIGNAL);
        if (sent > 0) {
            p += sent;
            n -= (size_t)sent;
        } else if (sent == 0 || (errno != EINTR &&
                   (errno != EAGAIN || !socket_ready(fd, POLLOUT, deadline)))) {
            return 0;
        }
    }
    return n == 0;
}

static int received_ack(int fd) {
    static const char status[] = "HTTP/1.1 204 ";
    char reply[sizeof status - 1];
    size_t have = 0;
    int64_t deadline = monotonic_ms() + PUSH_TIMEOUT_MS;
    while (have < sizeof reply && monotonic_ms() < deadline) {
        ssize_t n = recv(fd, reply + have, sizeof reply - have, 0);
        if (n > 0) {
            have += n;
        } else if (n == 0 || (errno != EINTR &&
                   (errno != EAGAIN || !socket_ready(fd, POLLIN, deadline)))) {
            return 0;
        }
    }
    return have == sizeof reply && memcmp(reply, status, sizeof reply) == 0;
}

static int push(int fd, const char *token) {
    struct sockaddr_in src = {.sin_family = AF_INET};
    struct sockaddr_in dst = {.sin_family = AF_INET, .sin_port = htons(PORT)};
    if (inet_pton(AF_INET, SOURCE, &src.sin_addr) != 1 ||
        inet_pton(AF_INET, TARGET, &dst.sin_addr) != 1 ||
        setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, ZT_IF, sizeof ZT_IF) ||
        bind(fd, (struct sockaddr *)&src, sizeof src) || !connect_ready(fd, &dst)) return 0;
    char h[384];
    int n = snprintf(h, sizeof h, "POST /push HTTP/1.1\r\nHost: " TARGET ":%d\r\n"
        "Authorization: Bearer %s\r\nContent-Type: text/plain; version=0.0.4\r\n"
        "Content-Length: %zu\r\nConnection: close\r\n\r\n", PORT, token, used_bytes);
    int64_t deadline = monotonic_ms() + PUSH_TIMEOUT_MS;
    return n > 0 && (size_t)n < sizeof h && send_all(fd, h, n, deadline) &&
           send_all(fd, payload, used_bytes, deadline) && received_ack(fd);
}
int main(int argc,char **argv) {
    if((argc==2 || argc==3) && !strcmp(argv[1],"--once")) {
        probe_init(argc==3 ? argv[2] : PROBE_CONFIG);
        probe_once();
        if(!collect()) return 1;
        return fwrite(payload,1,used_bytes,stdout)!=used_bytes || fflush(stdout) || errors;
    }
    if(argc!=1) return 2;
    char key[68];
    FILE *f=fopen("/etc/ax18-metrics.key","r");
    if(!f||!fgets(key,sizeof key,f)) return 3;
    fclose(f);key[strcspn(key,"\r\n")]=0;
    if(strlen(key)!=64||strspn(key,"0123456789abcdef")!=64) return 3;
    probe_init(PROBE_CONFIG);
    if(!second_sample_start() || !probe_start()) return 4;
    struct timespec next,now;
    clock_gettime(CLOCK_MONOTONIC,&next);
    for(;;) {
        if(collect()) {
            uint64_t batch = second_sample_emit(emit);
            int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
            if(fd>=0) {
                if(!overflow && push(fd,key)) {
                    second_sample_ack(batch);
                    probe_push_ok();
                }
                close(fd);
            }
        }
        clock_gettime(CLOCK_MONOTONIC,&now);
        do {next.tv_sec+=30;} while(next.tv_sec<now.tv_sec ||
            (next.tv_sec==now.tv_sec && next.tv_nsec<=now.tv_nsec));
        int err;
        do {err=clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&next,NULL);} while(err==EINTR);
        if(err) sleep(30);
    }
}
