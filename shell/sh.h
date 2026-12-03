/* shell/sh.h — встроенный POSIX-подобный интерпретатор .sh-скриптов для proshivkaOS.
 * Работает без malloc и без libc (фиксированные буферы), одинаково в профилях
 * text (shell.c), gui и touch (terminal_app.c), а также в хост-тестах.
 */
#ifndef PROSHIVKAOS_SH_H
#define PROSHIVKAOS_SH_H

#include <stddef.h>
#include <stdint.h>

#define SH_MAX_VARS      32
#define SH_VAR_NAME_MAX  32
#define SH_VAR_VAL_MAX   128
#define SH_LINE_MAX      256
#define SH_SCRIPT_MAX    4096
#define SH_MAX_STMTS     512
#define SH_MAX_ARGS      16
#define SH_MAX_DEPTH     12
#define SH_FOR_ITEMS_MAX 256

typedef struct {
    char name[SH_VAR_NAME_MAX];
    char val[SH_VAR_VAL_MAX];
    int  used;
} sh_var_t;

typedef struct sh_env {
    sh_var_t vars[SH_MAX_VARS];
    int      last_status;
    int      argc;
    const char **argv;
    int      exit_requested;
    int      exit_code;

    void *user;
    /* Выполнить одну развёрнутую строку команды (может содержать > / >>).
     * Возвращает код выхода (0 = успех, != 0 = ошибка). */
    int  (*exec_line)(void *user, char *line);
    /* Вывод текста в консоль/терминал. */
    void (*print)(void *user, const char *s);
    /* Чтение строки для команды `read VAR` (опционально, может быть NULL). */
    int  (*read_line)(void *user, char *buf, size_t max);
    /* Пауза в миллисекундах для `sleep` (опционально, может быть NULL). */
    void (*sleep_ms)(void *user, uint32_t ms);
    /* Преобразование относительного пути в абсолютный для test (-e/-f/-d/-s). */
    void (*resolve_path)(void *user, const char *in, char *out, size_t max);
    /* Проверка прерывания (Ctrl+C, опционально, может быть NULL). */
    int  (*check_cancel)(void *user);
} sh_env_t;

void sh_env_init(sh_env_t *env);
int  sh_set_var(sh_env_t *env, const char *name, const char *val);
const char *sh_get_var(const sh_env_t *env, const char *name);

/* Выполнить одну строку с разбором ; / && / ||, переменных и встроенных команд. */
int  sh_eval_line(sh_env_t *env, const char *line);

/* Выполнить скрипт из буфера в памяти (script_name используется как $0). */
int  sh_run_string(sh_env_t *env, const char *script_name, const char *src, size_t len,
                   int argc, const char **argv);

/* Прочитать и выполнить .sh-файл из RamFS. */
int  sh_run_file(sh_env_t *env, const char *path, int argc, const char **argv);

/* 1, если файл существует в RamFS и оканчивается на .sh или начинается с "#!". */
int  sh_is_script_file(const char *path);

#endif
