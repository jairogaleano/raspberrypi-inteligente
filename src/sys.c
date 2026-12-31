/* Métricas del sistema y red. */
#define _DEFAULT_SOURCE

#include <arpa/inet.h>
#include <net/if.h>
#include <ifaddrs.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "sys.h"
#include "utils.h"

/* ------------------------------------------------------------------------- */
/* CPU                                                                       */
/* ------------------------------------------------------------------------- */

double sys_cpu_percent(SysMetrics *sm) {
    double now = utils_now_sec();
    if (sm->last_cpu_ts > 0.0 && (now - sm->last_cpu_ts) < 1.0) {
        return sm->cached_cpu;
    }
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return sm->cached_cpu;

    unsigned long long user = 0, nice = 0, sys = 0, idle = 0, iowait = 0,
                       irq = 0, sirq = 0, steal = 0;
    int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                   &user, &nice, &sys, &idle, &iowait, &irq, &sirq, &steal);
    fclose(f);
    if (n < 4) return sm->cached_cpu;

    unsigned long long idle_all = idle + iowait;
    unsigned long long total =
        user + nice + sys + idle_all + irq + sirq + steal;

    if (sm->prev_total > 0 && total > sm->prev_total) {
        unsigned long long d_total = total - sm->prev_total;
        unsigned long long d_idle =
            (idle_all >= sm->prev_idle) ? (idle_all - sm->prev_idle) : 0;
        sm->cached_cpu = 100.0 * (double)(d_total - d_idle) / (double)d_total;
    }
    sm->prev_total = total;
    sm->prev_idle = idle_all;
    sm->last_cpu_ts = now;
    return sm->cached_cpu;
}

/* ------------------------------------------------------------------------- */
/* RAM                                                                       */
/* ------------------------------------------------------------------------- */

double sys_ram_percent(void) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return 0.0;
    char line[256];
    unsigned long long total = 0, avail = 0;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "MemTotal: %llu kB", &total) == 1) continue;
        if (sscanf(line, "MemAvailable: %llu kB", &avail) == 1) break;
    }
    fclose(f);
    if (total == 0) return 0.0;
    return 100.0 * (double)(total - avail) / (double)total;
}

/* ------------------------------------------------------------------------- */
/* Disco                                                                     */
/* ------------------------------------------------------------------------- */

double sys_disk_percent(const char *path) {
    struct statvfs sv;
    if (statvfs(path, &sv) != 0 || sv.f_blocks == 0) return 0.0;
    unsigned long long used = sv.f_blocks - sv.f_bfree;
    unsigned long long avail_total = used + sv.f_bavail;
    if (avail_total == 0) return 0.0;
    return 100.0 * (double)used / (double)avail_total;
}

bool sys_is_mountpoint(const char *path) {
    struct stat st_path, st_parent;
    if (stat(path, &st_path) != 0) return false;
    char parent[MAX_PATH_LEN + 4];
    snprintf(parent, sizeof(parent), "%s/..", path);
    if (stat(parent, &st_parent) != 0) return false;
    return st_path.st_dev != st_parent.st_dev;
}

/* ------------------------------------------------------------------------- */
/* Temperatura CPU                                                           */
/* ------------------------------------------------------------------------- */

double sys_cpu_temp(void) {
    FILE *f = fopen("/sys/class/thermal/thermal_zone0/temp", "r");
    if (!f) return 0.0;
    long raw = 0;
    if (fscanf(f, "%ld", &raw) != 1) raw = 0;
    fclose(f);
    return (double)raw / 1000.0;
}

/* ------------------------------------------------------------------------- */
/* Red                                                                       */
/* ------------------------------------------------------------------------- */

void net_get_type(char *out, size_t sz) {
    FILE *f = fopen("/proc/net/route", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            char iface[64], dest[64];
            if (sscanf(line, "%63s %63s", iface, dest) == 2 &&
                strcmp(dest, "00000000") == 0) {
                snprintf(out, sz, "%s", iface);
                fclose(f);
                return;
            }
        }
        fclose(f);
    }
    snprintf(out, sz, "desconocida");
}

void net_get_ip(char *out, size_t sz) {
    char prefer[64];
    net_get_type(prefer, sizeof(prefer));

    struct ifaddrs *ifap = NULL;
    if (getifaddrs(&ifap) != 0) {
        snprintf(out, sz, "Sin red");
        return;
    }

    char fallback[INET_ADDRSTRLEN] = "";
    for (const struct ifaddrs *ifa = ifap; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK))
            continue;
        char ip[INET_ADDRSTRLEN];
        if (!inet_ntop(AF_INET,
                       &((const struct sockaddr_in *)ifa->ifa_addr)->sin_addr,
                       ip, sizeof(ip))) {
            continue;
        }
        if (strncmp(ip, "169.254.", 8) == 0) continue;
        if (strcmp(ifa->ifa_name, prefer) == 0) {
            snprintf(out, sz, "%s", ip);
            freeifaddrs(ifap);
            return;
        }
        if (!fallback[0]) snprintf(fallback, sizeof(fallback), "%s", ip);
    }
    freeifaddrs(ifap);
    snprintf(out, sz, "%s", fallback[0] ? fallback : "Sin red");
}
