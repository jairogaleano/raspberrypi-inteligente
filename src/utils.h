#ifndef UTILS_H
#define UTILS_H

#include <stdbool.h>
#include <stddef.h>

/* Devuelve segundos monotónicos como double. */
double utils_now_sec(void);

/* Log con timestamp a stdout. */
void utils_log_msg(const char *fmt, ...);

/* Duerme 'sec' segundos (puede ser fracción). */
void utils_sleep_sec(double sec);

/* Comprueba si un binario existe y es ejecutable. */
bool utils_binary_exists(const char *name);

/* Lee un fichero de configuración tipo YAML simple y extrae pares clave:valor.
 * Retorna un buffer estático (no liberar) con el valor, o NULL si no existe. */
const char *utils_yaml_get(const char *path, const char *key);

/* Devuelve el directorio donde está el ejecutable actual. */
void utils_get_base_dir(char *out, size_t out_sz);

#endif /* UTILS_H */
