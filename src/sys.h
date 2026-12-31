#ifndef SYS_H
#define SYS_H

#include <stdbool.h>

typedef struct {
    double cpu_percent;
    double ram_percent;
    double disk_percent;
    double cpu_temp;

    /* Caché interna para cálculo de CPU (no tocar desde fuera). */
    unsigned long long prev_total;
    unsigned long long prev_idle;
    double last_cpu_ts;
    double cached_cpu;
} SysMetrics;

/* Lee el porcentaje de CPU. */
double sys_cpu_percent(SysMetrics *sm);

/* Lee el porcentaje de RAM. */
double sys_ram_percent(void);

/* Lee el porcentaje de disco para una ruta dada. */
double sys_disk_percent(const char *path);

/* Comprueba si una ruta es punto de montaje. */
bool sys_is_mountpoint(const char *path);

/* Lee la temperatura de la CPU. */
double sys_cpu_temp(void);

/* Obtiene el tipo de red. */
void net_get_type(char *out, size_t sz);

/* Obtiene la IP de la red activa. */
void net_get_ip(char *out, size_t sz);

#endif /* SYS_H */
