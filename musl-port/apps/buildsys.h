/* apps/buildsys.h — встроенные cmake и ninja для сборки программ в proshivkaOS.
 * Работает поверх RamFS и poscc (cc / c++) во всех профилях (text, gui, touch).
 */
#ifndef PROSHIVKAOS_BUILDSYS_H
#define PROSHIVKAOS_BUILDSYS_H

#include <stddef.h>

typedef struct {
    void *user;
    const char *cwd;
    void (*print)(void *user, const char *s);
    int  (*exec_line)(void *user, char *line);
    void (*resolve_path)(void *user, const char *in, char *out, size_t max);
    int  (*check_cancel)(void *user);
} buildsys_ctx_t;

int ninja_main(const buildsys_ctx_t *ctx, int argc, char **argv);
int cmake_main(const buildsys_ctx_t *ctx, int argc, char **argv);

#endif
