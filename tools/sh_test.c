/* tools/sh_test.c — хост-тесты встроенного интерпретатора shell/sh.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "hal.h"
#include "ramfs.h"
#include "sh.h"

/* Заглушки HAL, нужные ramfs.c при сборке на хосте */
void hal_panic(const char *msg) {
    fprintf(stderr, "PANIC: %s\n", msg);
    abort();
}
void hal_console_write(const char *s) { (void)s; }
void hal_console_putc(char c) { (void)c; }

typedef struct {
    char out[4096];
    size_t len;
    const char *read_input;
} test_ctx_t;

static void ctx_append(test_ctx_t *ctx, const char *s) {
    size_t n = strlen(s);
    if (ctx->len + n >= sizeof(ctx->out))
        n = sizeof(ctx->out) - 1 - ctx->len;
    memcpy(ctx->out + ctx->len, s, n);
    ctx->len += n;
    ctx->out[ctx->len] = '\0';
}

static int test_exec_line(void *user, char *line) {
    test_ctx_t *ctx = (test_ctx_t *)user;
    char *p = line;
    while (*p == ' ') p++;

    if (strncmp(p, "echo", 4) == 0 && (p[4] == '\0' || p[4] == ' ')) {
        const char *arg = p + 4;
        while (*arg == ' ') arg++;
        ctx_append(ctx, arg);
        ctx_append(ctx, "\n");
        return 0;
    }
    if (strncmp(p, "ok", 2) == 0 && (p[2] == '\0' || p[2] == ' ')) {
        return 0;
    }
    if (strncmp(p, "fail", 4) == 0 && (p[4] == '\0' || p[4] == ' ')) {
        return 1;
    }
    if (strncmp(p, "touch ", 6) == 0) {
        return ramfs_touch(p + 6) == 0 ? 0 : 1;
    }
    return 127;
}

static void test_print(void *user, const char *s) {
    ctx_append((test_ctx_t *)user, s);
}

static int test_readline(void *user, char *buf, size_t max) {
    test_ctx_t *ctx = (test_ctx_t *)user;
    if (!ctx->read_input) return -1;
    strncpy(buf, ctx->read_input, max - 1);
    buf[max - 1] = '\0';
    return 0;
}

static void setup_env(sh_env_t *env, test_ctx_t *ctx) {
    memset(ctx, 0, sizeof(*ctx));
    sh_env_init(env);
    env->user = ctx;
    env->exec_line = test_exec_line;
    env->print = test_print;
    env->read_line = test_readline;
}

int main(void) {
    ramfs_init();
    sh_env_t env;
    test_ctx_t ctx;

    /* 1. Переменные и кавычки */
    setup_env(&env, &ctx);
    const char *s1 =
        "A=hello\n"
        "B=\"$A world\"\n"
        "C='$A'\n"
        "echo $B\n"
        "echo ${C}\n"
        "unset A\n"
        "echo \"$A\"\n";
    int rc = sh_run_string(&env, "t1.sh", s1, strlen(s1), 0, NULL);
    assert(rc == 0);
    assert(strcmp(ctx.out, "hello world\n$A\n\n") == 0);

    /* 2. Арифметика и позиционные параметры */
    setup_env(&env, &ctx);
    const char *argv2[] = { "script.sh", "10", "20" };
    const char *s2 =
        "sum=$(( $1 + $2 * 2 ))\n"
        "echo $sum $# $0\n";
    rc = sh_run_string(&env, "script.sh", s2, strlen(s2), 3, argv2);
    assert(rc == 0);
    assert(strcmp(ctx.out, "50 2 script.sh\n") == 0);

    /* 3. if / elif / else / fi и test [ ] */
    setup_env(&env, &ctx);
    const char *s3 =
        "X=5\n"
        "if [ $X -lt 3 ]; then\n"
        "  echo low\n"
        "elif [ $X -eq 5 ]; then\n"
        "  if [ -n \"$X\" ]; then echo mid; fi\n"
        "else\n"
        "  echo high\n"
        "fi\n";
    rc = sh_run_string(&env, "t3.sh", s3, strlen(s3), 0, NULL);
    assert(rc == 0);
    assert(strcmp(ctx.out, "mid\n") == 0);

    /* 4. while + continue + break */
    setup_env(&env, &ctx);
    const char *s4 =
        "i=0\n"
        "while [ $i -lt 5 ]; do\n"
        "  i=$((i + 1))\n"
        "  if [ $i -eq 2 ]; then continue; fi\n"
        "  if [ $i -eq 4 ]; then break; fi\n"
        "  echo $i\n"
        "done\n";
    rc = sh_run_string(&env, "t4.sh", s4, strlen(s4), 0, NULL);
    assert(rc == 0);
    assert(strcmp(ctx.out, "1\n3\n") == 0);

    /* 5. for loop + nested if */
    setup_env(&env, &ctx);
    const char *s5 =
        "for item in alpha beta gamma; do\n"
        "  if [ \"$item\" != \"beta\" ]; then\n"
        "    echo $item\n"
        "  fi\n"
        "done\n";
    rc = sh_run_string(&env, "t5.sh", s5, strlen(s5), 0, NULL);
    assert(rc == 0);
    assert(strcmp(ctx.out, "alpha\ngamma\n") == 0);

    /* 6. &&, ||, ;, $? и exit */
    setup_env(&env, &ctx);
    const char *s6 =
        "ok && echo yes1\n"
        "fail && echo no1\n"
        "fail || echo yes2\n"
        "ok || echo no2\n"
        "exit 42\n"
        "echo unreachable\n";
    rc = sh_run_string(&env, "t6.sh", s6, strlen(s6), 0, NULL);
    assert(rc == 42);
    assert(strcmp(ctx.out, "yes1\nyes2\n") == 0);

    /* 7. read */
    setup_env(&env, &ctx);
    ctx.read_input = "proshivka";
    const char *s7 = "read NAME\necho hi $NAME\n";
    rc = sh_run_string(&env, "t7.sh", s7, strlen(s7), 0, NULL);
    assert(rc == 0);
    assert(strcmp(ctx.out, "hi proshivka\n") == 0);

    /* 8. Файл в RamFS + test -f/-d + шебанг */
    assert(ramfs_mkdir("/scripts") == 0);
    assert(ramfs_touch("/scripts/demo.sh") == 0);
    const char *file_src =
        "#!/bin/sh\n"
        "if [ -d /scripts ] && [ -f /scripts/demo.sh ]; then\n"
        "  echo found $1\n"
        "fi\n";
    assert(ramfs_write("/scripts/demo.sh", file_src, strlen(file_src)) == 0);
    assert(sh_is_script_file("/scripts/demo.sh") == 1);

    setup_env(&env, &ctx);
    const char *fargv[] = { "/scripts/demo.sh", "ok!" };
    rc = sh_run_file(&env, "/scripts/demo.sh", 2, fargv);
    assert(rc == 0);
    assert(strcmp(ctx.out, "found ok!\n") == 0);

    printf("sh_test: ALL OK\n");
    return 0;
}
