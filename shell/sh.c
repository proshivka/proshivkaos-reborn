/* shell/sh.c — встроенный интерпретатор .sh-скриптов для proshivkaOS. */
#include "sh.h"
#include "ramfs.h"

/* ---------------- Вспомогательные функции без libc ---------------- */

static size_t sh_strlen(const char *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

static int sh_strcmp(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

static int sh_strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i] || !a[i])
            return (unsigned char)a[i] - (unsigned char)b[i];
    }
    return 0;
}

static void sh_strcpy(char *dst, const char *src, size_t max) {
    if (!max) return;
    size_t i = 0;
    while (src && src[i] && i + 1 < max) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int sh_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int sh_is_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int sh_is_alnum(char c) {
    return sh_is_alpha(c) || (c >= '0' && c <= '9');
}

static int sh_is_digit(char c) {
    return c >= '0' && c <= '9';
}

static int sh_atoi(const char *s, int *ok) {
    int sign = 1;
    long val = 0;
    int any = 0;
    while (sh_is_space(*s)) s++;
    if (*s == '-') { sign = -1; s++; }
    else if (*s == '+') { s++; }
    while (sh_is_digit(*s)) {
        val = val * 10 + (*s - '0');
        s++;
        any = 1;
    }
    while (sh_is_space(*s)) s++;
    if (ok) *ok = (any && *s == '\0');
    return (int)(val * sign);
}

static void sh_itoa(int v, char *buf, size_t max) {
    if (!max) return;
    char tmp[16];
    int n = 0;
    unsigned int uv;
    int neg = 0;
    if (v < 0) {
        neg = 1;
        uv = (unsigned int)(-(long)v);
    } else {
        uv = (unsigned int)v;
    }
    if (uv == 0) tmp[n++] = '0';
    while (uv > 0 && n < (int)sizeof(tmp)) {
        tmp[n++] = (char)('0' + (uv % 10));
        uv /= 10;
    }
    size_t pos = 0;
    if (neg && pos + 1 < max) buf[pos++] = '-';
    while (n > 0 && pos + 1 < max) buf[pos++] = tmp[--n];
    buf[pos] = '\0';
}

static void sh_err(sh_env_t *env, const char *a, const char *b) {
    if (!env || !env->print) return;
    env->print(env->user, "sh: ");
    if (a) env->print(env->user, a);
    if (b) env->print(env->user, b);
    env->print(env->user, "\n");
}

/* ---------------- Переменные ---------------- */

void sh_env_init(sh_env_t *env) {
    uint8_t *p = (uint8_t *)env;
    for (size_t i = 0; i < sizeof(*env); i++) p[i] = 0;
}

int sh_set_var(sh_env_t *env, const char *name, const char *val) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < SH_MAX_VARS; i++) {
        if (env->vars[i].used && sh_strcmp(env->vars[i].name, name) == 0) {
            sh_strcpy(env->vars[i].val, val ? val : "", SH_VAR_VAL_MAX);
            return 0;
        }
    }
    for (int i = 0; i < SH_MAX_VARS; i++) {
        if (!env->vars[i].used) {
            env->vars[i].used = 1;
            sh_strcpy(env->vars[i].name, name, SH_VAR_NAME_MAX);
            sh_strcpy(env->vars[i].val, val ? val : "", SH_VAR_VAL_MAX);
            return 0;
        }
    }
    return -1;
}

static void sh_unset_var(sh_env_t *env, const char *name) {
    if (!name || !name[0]) return;
    for (int i = 0; i < SH_MAX_VARS; i++) {
        if (env->vars[i].used && sh_strcmp(env->vars[i].name, name) == 0) {
            env->vars[i].used = 0;
            env->vars[i].name[0] = '\0';
            env->vars[i].val[0] = '\0';
            return;
        }
    }
}

const char *sh_get_var(const sh_env_t *env, const char *name) {
    if (!name || !name[0]) return "";
    for (int i = 0; i < SH_MAX_VARS; i++) {
        if (env->vars[i].used && sh_strcmp(env->vars[i].name, name) == 0)
            return env->vars[i].val;
    }
    return "";
}

/* ---------------- Арифметика $(( ... )) ---------------- */

typedef struct {
    const sh_env_t *env;
    const char *p;
    int err;
} sh_arith_t;

static long arith_expr(sh_arith_t *a);

static void arith_skip(sh_arith_t *a) {
    while (sh_is_space(*a->p)) a->p++;
}

static long arith_primary(sh_arith_t *a) {
    arith_skip(a);
    if (*a->p == '(') {
        a->p++;
        long v = arith_expr(a);
        arith_skip(a);
        if (*a->p == ')') a->p++;
        return v;
    }
    if (*a->p == '+' || *a->p == '-' || *a->p == '!') {
        char op = *a->p++;
        long v = arith_primary(a);
        if (op == '-') return -v;
        if (op == '!') return !v;
        return v;
    }
    if (sh_is_digit(*a->p)) {
        long v = 0;
        while (sh_is_digit(*a->p)) {
            v = v * 10 + (*a->p - '0');
            a->p++;
        }
        return v;
    }
    if (*a->p == '$' || sh_is_alpha(*a->p)) {
        if (*a->p == '$') a->p++;
        if (*a->p == '?') {
            a->p++;
            return a->env->last_status;
        }
        if (sh_is_digit(*a->p)) {
            int idx = *a->p++ - '0';
            if (a->env->argv && idx < a->env->argc && a->env->argv[idx])
                return sh_atoi(a->env->argv[idx], 0);
            return 0;
        }
        char name[SH_VAR_NAME_MAX];
        size_t n = 0;
        while (sh_is_alnum(*a->p)) {
            if (n + 1 < sizeof(name)) name[n++] = *a->p;
            a->p++;
        }
        name[n] = '\0';
        const char *val = sh_get_var(a->env, name);
        return sh_atoi(val, 0);
    }
    a->err = 1;
    return 0;
}

static long arith_mul(sh_arith_t *a) {
    long lhs = arith_primary(a);
    for (;;) {
        arith_skip(a);
        char op = *a->p;
        if (op != '*' && op != '/' && op != '%') break;
        a->p++;
        long rhs = arith_primary(a);
        if (op == '*') lhs *= rhs;
        else if (op == '/') {
            if (rhs == 0) { a->err = 1; lhs = 0; }
            else lhs /= rhs;
        } else {
            if (rhs == 0) { a->err = 1; lhs = 0; }
            else lhs %= rhs;
        }
    }
    return lhs;
}

static long arith_add(sh_arith_t *a) {
    long lhs = arith_mul(a);
    for (;;) {
        arith_skip(a);
        char op = *a->p;
        if (op != '+' && op != '-') break;
        a->p++;
        long rhs = arith_mul(a);
        if (op == '+') lhs += rhs;
        else lhs -= rhs;
    }
    return lhs;
}

static long arith_cmp(sh_arith_t *a) {
    long lhs = arith_add(a);
    for (;;) {
        arith_skip(a);
        if (a->p[0] == '=' && a->p[1] == '=') {
            a->p += 2; lhs = (lhs == arith_add(a));
        } else if (a->p[0] == '!' && a->p[1] == '=') {
            a->p += 2; lhs = (lhs != arith_add(a));
        } else if (a->p[0] == '<' && a->p[1] == '=') {
            a->p += 2; lhs = (lhs <= arith_add(a));
        } else if (a->p[0] == '>' && a->p[1] == '=') {
            a->p += 2; lhs = (lhs >= arith_add(a));
        } else if (a->p[0] == '<') {
            a->p++; lhs = (lhs < arith_add(a));
        } else if (a->p[0] == '>') {
            a->p++; lhs = (lhs > arith_add(a));
        } else {
            break;
        }
    }
    return lhs;
}

static long arith_expr(sh_arith_t *a) {
    return arith_cmp(a);
}

/* ---------------- Подстановка переменных ---------------- */

static void buf_append_str(char *out, size_t *pos, size_t max, const char *s) {
    while (s && *s && *pos + 1 < max)
        out[(*pos)++] = *s++;
}

/* Разворачивает $VAR / ${VAR} / $? / $# / $0..$9 / $@ / $* / $((expr))
 * начиная с *pp (где (*pp)[0] == '$'). Сдвигает *pp за конец конструкции. */
static void expand_dollar(const sh_env_t *env, const char **pp,
                          char *out, size_t *pos, size_t max) {
    const char *p = *pp + 1; /* skip '$' */

    if (*p == '(' && p[1] == '(') {
        p += 2;
        const char *start = p;
        int depth = 1;
        while (*p && depth > 0) {
            if (p[0] == '(' && p[1] == '(') { depth++; p += 2; continue; }
            if (p[0] == ')' && p[1] == ')') {
                depth--;
                if (depth == 0) break;
                p += 2;
                continue;
            }
            p++;
        }
        char expr_buf[SH_LINE_MAX];
        size_t elen = (size_t)(p - start);
        if (elen >= sizeof(expr_buf)) elen = sizeof(expr_buf) - 1;
        for (size_t i = 0; i < elen; i++) expr_buf[i] = start[i];
        expr_buf[elen] = '\0';
        if (p[0] == ')' && p[1] == ')') p += 2;

        sh_arith_t a = { env, expr_buf, 0 };
        long val = arith_expr(&a);
        char num[16];
        sh_itoa((int)val, num, sizeof(num));
        buf_append_str(out, pos, max, num);
        *pp = p;
        return;
    }

    if (*p == '?') {
        char num[16];
        sh_itoa(env->last_status, num, sizeof(num));
        buf_append_str(out, pos, max, num);
        *pp = p + 1;
        return;
    }

    if (*p == '#') {
        int n = (env->argc > 0) ? (env->argc - 1) : 0;
        char num[16];
        sh_itoa(n, num, sizeof(num));
        buf_append_str(out, pos, max, num);
        *pp = p + 1;
        return;
    }

    if (*p == '@' || *p == '*') {
        for (int i = 1; i < env->argc; i++) {
            if (i > 1 && *pos + 1 < max) out[(*pos)++] = ' ';
            buf_append_str(out, pos, max, env->argv[i]);
        }
        *pp = p + 1;
        return;
    }

    if (sh_is_digit(*p)) {
        int idx = *p - '0';
        if (env->argv && idx < env->argc && env->argv[idx])
            buf_append_str(out, pos, max, env->argv[idx]);
        *pp = p + 1;
        return;
    }

    if (*p == '{') {
        p++;
        char name[SH_VAR_NAME_MAX];
        size_t n = 0;
        while (*p && *p != '}') {
            if (n + 1 < sizeof(name)) name[n++] = *p;
            p++;
        }
        name[n] = '\0';
        if (*p == '}') p++;
        if (sh_strcmp(name, "?") == 0) {
            char num[16];
            sh_itoa(env->last_status, num, sizeof(num));
            buf_append_str(out, pos, max, num);
        } else if (sh_strcmp(name, "#") == 0) {
            int cnt = (env->argc > 0) ? (env->argc - 1) : 0;
            char num[16];
            sh_itoa(cnt, num, sizeof(num));
            buf_append_str(out, pos, max, num);
        } else if (n == 1 && sh_is_digit(name[0])) {
            int idx = name[0] - '0';
            if (env->argv && idx < env->argc && env->argv[idx])
                buf_append_str(out, pos, max, env->argv[idx]);
        } else {
            buf_append_str(out, pos, max, sh_get_var(env, name));
        }
        *pp = p;
        return;
    }

    if (sh_is_alpha(*p)) {
        char name[SH_VAR_NAME_MAX];
        size_t n = 0;
        while (sh_is_alnum(*p)) {
            if (n + 1 < sizeof(name)) name[n++] = *p;
            p++;
        }
        name[n] = '\0';
        buf_append_str(out, pos, max, sh_get_var(env, name));
        *pp = p;
        return;
    }

    /* Одинокий '$' */
    if (*pos + 1 < max) out[(*pos)++] = '$';
    *pp = p;
}

/* Разворачивает переменные и снимает кавычки в плоскую строку (для exec_line). */
static void sh_expand_flat(const sh_env_t *env, const char *in, char *out, size_t max) {
    size_t pos = 0;
    const char *p = in;
    int sq = 0, dq = 0;
    while (*p && pos + 1 < max) {
        char c = *p;
        if (!dq && c == '\'') {
            sq = !sq;
            p++;
            continue;
        }
        if (!sq && c == '"') {
            dq = !dq;
            p++;
            continue;
        }
        if (!sq && c == '\\' && p[1]) {
            p++;
            out[pos++] = *p++;
            continue;
        }
        if (!sq && c == '$') {
            expand_dollar(env, &p, out, &pos, max);
            continue;
        }
        out[pos++] = *p++;
    }
    out[pos] = '\0';
}

/* Разбирает строку в argv[] с сохранением пустых кавычек и пробелов внутри кавычек. */
static int sh_parse_args(const sh_env_t *env, const char *in,
                         char *buf, size_t buf_max,
                         char *argv[], int max_args) {
    int argc = 0;
    size_t pos = 0;
    const char *p = in;

    while (*p && argc < max_args) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;

        argv[argc++] = &buf[pos];
        int sq = 0, dq = 0;
        while (*p && pos + 1 < buf_max) {
            char c = *p;
            if (!sq && !dq && (c == ' ' || c == '\t')) break;
            if (!dq && c == '\'') { sq = !sq; p++; continue; }
            if (!sq && c == '"')  { dq = !dq; p++; continue; }
            if (!sq && c == '\\' && p[1]) {
                p++;
                buf[pos++] = *p++;
                continue;
            }
            if (!sq && c == '$') {
                expand_dollar(env, &p, buf, &pos, buf_max);
                continue;
            }
            buf[pos++] = *p++;
        }
        if (pos < buf_max) buf[pos++] = '\0';
        else { buf[buf_max - 1] = '\0'; break; }
    }
    return argc;
}

/* ---------------- Встроенная команда test / [ ] ---------------- */

static int eval_test_expr(sh_env_t *env, int argc, char *argv[]) {
    if (argc == 0) return 1;

    if (sh_strcmp(argv[0], "!") == 0)
        return eval_test_expr(env, argc - 1, argv + 1) ? 0 : 1;

    if (argc == 1)
        return argv[0][0] != '\0' ? 0 : 1;

    if (argc == 2) {
        const char *op = argv[0];
        const char *arg = argv[1];
        if (sh_strcmp(op, "-z") == 0) return arg[0] == '\0' ? 0 : 1;
        if (sh_strcmp(op, "-n") == 0) return arg[0] != '\0' ? 0 : 1;

        char path[RAMFS_MAX_PATH_LEN];
        if (env->resolve_path) env->resolve_path(env->user, arg, path, sizeof(path));
        else sh_strcpy(path, arg, sizeof(path));

        const ramfs_file_t *f = ramfs_lookup(path);
        if (sh_strcmp(op, "-e") == 0) return f ? 0 : 1;
        if (sh_strcmp(op, "-f") == 0) return (f && !f->is_dir) ? 0 : 1;
        if (sh_strcmp(op, "-d") == 0) return (f && f->is_dir) ? 0 : 1;
        if (sh_strcmp(op, "-s") == 0) return (f && !f->is_dir && f->size > 0) ? 0 : 1;
        return 1;
    }

    if (argc == 3) {
        const char *a = argv[0];
        const char *op = argv[1];
        const char *b = argv[2];
        if (sh_strcmp(op, "=") == 0 || sh_strcmp(op, "==") == 0)
            return sh_strcmp(a, b) == 0 ? 0 : 1;
        if (sh_strcmp(op, "!=") == 0)
            return sh_strcmp(a, b) != 0 ? 0 : 1;

        int ok1 = 0, ok2 = 0;
        int n1 = sh_atoi(a, &ok1);
        int n2 = sh_atoi(b, &ok2);
        if (!ok1 || !ok2) return 1;
        if (sh_strcmp(op, "-eq") == 0) return (n1 == n2) ? 0 : 1;
        if (sh_strcmp(op, "-ne") == 0) return (n1 != n2) ? 0 : 1;
        if (sh_strcmp(op, "-lt") == 0) return (n1 <  n2) ? 0 : 1;
        if (sh_strcmp(op, "-le") == 0) return (n1 <= n2) ? 0 : 1;
        if (sh_strcmp(op, "-gt") == 0) return (n1 >  n2) ? 0 : 1;
        if (sh_strcmp(op, "-ge") == 0) return (n1 >= n2) ? 0 : 1;
        return 1;
    }

    return 1;
}

static int builtin_test(sh_env_t *env, int argc, char *argv[]) {
    if (sh_strcmp(argv[0], "[") == 0) {
        if (argc < 2 || sh_strcmp(argv[argc - 1], "]") != 0) {
            sh_err(env, "[: ожидается ']'", 0);
            return 2;
        }
        return eval_test_expr(env, argc - 2, argv + 1);
    }
    return eval_test_expr(env, argc - 1, argv + 1);
}

/* Проверяет, является ли токен присваиванием NAME=VAL (NAME начинается с буквы/_). */
static int is_assign_token(const char *s, char *name_out, size_t name_max, const char **val_out) {
    if (!s || !sh_is_alpha(s[0])) return 0;
    size_t i = 0;
    while (s[i] && s[i] != '=') {
        if (!sh_is_alnum(s[i])) return 0;
        if (i + 1 < name_max) name_out[i] = s[i];
        i++;
    }
    if (s[i] != '=') return 0;
    name_out[i < name_max ? i : name_max - 1] = '\0';
    *val_out = &s[i + 1];
    return 1;
}

/* ---------------- Выполнение одной простой команды ---------------- */

static int exec_simple(sh_env_t *env, const char *raw_cmd) {
    while (*raw_cmd == ' ' || *raw_cmd == '\t') raw_cmd++;
    if (!*raw_cmd || *raw_cmd == '#') return env->last_status;

    char arg_buf[SH_LINE_MAX * 2];
    char *argv[SH_MAX_ARGS];
    int argc = sh_parse_args(env, raw_cmd, arg_buf, sizeof(arg_buf), argv, SH_MAX_ARGS);
    if (argc == 0) return env->last_status;

    /* Присваивания VAR=VAL (все токены вида NAME=VAL) */
    {
        char vname[SH_VAR_NAME_MAX];
        const char *vval = 0;
        int all_assign = 1;
        for (int i = 0; i < argc; i++) {
            if (!is_assign_token(argv[i], vname, sizeof(vname), &vval)) {
                all_assign = 0;
                break;
            }
        }
        if (all_assign) {
            for (int i = 0; i < argc; i++) {
                is_assign_token(argv[i], vname, sizeof(vname), &vval);
                sh_set_var(env, vname, vval);
            }
            return 0;
        }
    }

    if (sh_strcmp(argv[0], "true") == 0 || sh_strcmp(argv[0], ":") == 0)
        return 0;
    if (sh_strcmp(argv[0], "false") == 0)
        return 1;
    if (sh_strcmp(argv[0], "test") == 0 || sh_strcmp(argv[0], "[") == 0)
        return builtin_test(env, argc, argv);

    if (sh_strcmp(argv[0], "export") == 0) {
        char vname[SH_VAR_NAME_MAX];
        const char *vval = 0;
        for (int i = 1; i < argc; i++) {
            if (is_assign_token(argv[i], vname, sizeof(vname), &vval))
                sh_set_var(env, vname, vval);
        }
        return 0;
    }

    if (sh_strcmp(argv[0], "unset") == 0) {
        for (int i = 1; i < argc; i++) sh_unset_var(env, argv[i]);
        return 0;
    }

    if (sh_strcmp(argv[0], "exit") == 0) {
        int code = env->last_status;
        if (argc > 1) {
            int ok = 0;
            int c = sh_atoi(argv[1], &ok);
            if (ok) code = c;
        }
        env->exit_requested = 1;
        env->exit_code = code;
        return code;
    }

    if (sh_strcmp(argv[0], "sleep") == 0) {
        if (argc < 2) return 1;
        if (env->sleep_ms) {
            const char *s = argv[1];
            size_t len = sh_strlen(s);
            uint32_t ms = 0;
            if (len > 2 && s[len - 2] == 'm' && s[len - 1] == 's') {
                char num[16];
                sh_strcpy(num, s, len - 1 < sizeof(num) ? len - 1 : sizeof(num));
                int v = sh_atoi(num, 0);
                ms = v > 0 ? (uint32_t)v : 0;
            } else {
                int v = sh_atoi(s, 0);
                ms = v > 0 ? (uint32_t)v * 1000u : 0;
            }
            env->sleep_ms(env->user, ms);
        }
        return 0;
    }

    if (sh_strcmp(argv[0], "read") == 0) {
        const char *vname = (argc > 1) ? argv[1] : "REPLY";
        if (!env->read_line) return 1;
        char line[SH_VAR_VAL_MAX];
        if (env->read_line(env->user, line, sizeof(line)) != 0) return 1;
        sh_set_var(env, vname, line);
        return 0;
    }

    /* Внешняя по отношению к интерпретатору команда (shell.c / terminal_app.c) */
    if (!env->exec_line) return 127;
    char expanded[SH_LINE_MAX];
    sh_expand_flat(env, raw_cmd, expanded, sizeof(expanded));
    return env->exec_line(env->user, expanded);
}

/* Выполняет одну строку с поддержкой && и || (без учёта ;). */
static int exec_and_or(sh_env_t *env, const char *stmt) {
    char buf[SH_LINE_MAX];
    sh_strcpy(buf, stmt, sizeof(buf));

    char *p = buf;
    int next_op = 0; /* 0 = безусловно, 1 = &&, 2 = || */
    int rc = env->last_status;

    while (*p && !env->exit_requested) {
        char *seg = p;
        int sq = 0, dq = 0;
        int found_op = 0;

        while (*p) {
            char c = *p;
            if (!dq && c == '\'') { sq = !sq; p++; continue; }
            if (!sq && c == '"')  { dq = !dq; p++; continue; }
            if (!sq && c == '\\' && p[1]) { p += 2; continue; }
            if (!sq && !dq) {
                if (c == '#' && (p == buf || sh_is_space(p[-1]))) { *p = '\0'; break; }
                if (c == '&' && p[1] == '&') {
                    *p = '\0';
                    p += 2;
                    found_op = 1;
                    break;
                }
                if (c == '|' && p[1] == '|') {
                    *p = '\0';
                    p += 2;
                    found_op = 2;
                    break;
                }
            }
            p++;
        }

        int should_run = (next_op == 0) ||
                         (next_op == 1 && rc == 0) ||
                         (next_op == 2 && rc != 0);
        if (should_run) {
            rc = exec_simple(env, seg);
            env->last_status = rc;
        }
        next_op = found_op;
    }
    return rc;
}

/* ---------------- Нарезка скрипта на операторы ---------------- */

typedef struct {
    uint16_t off;
    uint16_t len;
} sh_span_t;

static void add_stmt(const char *src, size_t start, size_t end,
                     sh_span_t *stmts, int *count) {
    while (start < end && sh_is_space(src[start])) start++;
    while (end > start && sh_is_space(src[end - 1])) end--;
    if (start >= end) return;
    if (*count >= SH_MAX_STMTS) return;
    stmts[*count].off = (uint16_t)start;
    stmts[*count].len = (uint16_t)(end - start);
    (*count)++;
}

/* Если оператор начинается с "then cmd", "do cmd", "else cmd", "elif ...",
 * отделяем ведущее ключевое слово, чтобы работали однострочники
 * вида `if ...; then echo ok; fi`. */
static int split_kw_prefix(const char *s, size_t len, const char *kw) {
    size_t kwlen = sh_strlen(kw);
    if (len <= kwlen) return 0;
    if (sh_strncmp(s, kw, kwlen) != 0) return 0;
    if (!sh_is_space(s[kwlen])) return 0;
    return (int)kwlen;
}

static int parse_statements(const char *src, size_t len, sh_span_t *stmts) {
    int count = 0;
    size_t i = 0;
    size_t stmt_start = 0;
    int sq = 0, dq = 0;

    while (i < len && count < SH_MAX_STMTS) {
        char c = src[i];
        if (!dq && c == '\'') { sq = !sq; i++; continue; }
        if (!sq && c == '"')  { dq = !dq; i++; continue; }
        if (!sq && c == '\\' && i + 1 < len) { i += 2; continue; }

        if (!sq && !dq && c == '#' && (i == stmt_start || sh_is_space(src[i - 1]) || src[i - 1] == ';')) {
            add_stmt(src, stmt_start, i, stmts, &count);
            while (i < len && src[i] != '\n') i++;
            if (i < len && src[i] == '\n') i++;
            stmt_start = i;
            continue;
        }

        if (!sq && !dq && (c == '\n' || c == ';')) {
            add_stmt(src, stmt_start, i, stmts, &count);
            i++;
            stmt_start = i;
            continue;
        }
        i++;
    }
    if (stmt_start < len)
        add_stmt(src, stmt_start, len, stmts, &count);

    /* Вторым проходом отщепляем "then <cmd>", "do <cmd>", "else <cmd>" */
    sh_span_t expanded[SH_MAX_STMTS];
    int ecount = 0;
    for (int k = 0; k < count && ecount < SH_MAX_STMTS; k++) {
        size_t off = stmts[k].off;
        size_t slen = stmts[k].len;
        const char *p = src + off;
        int kw = split_kw_prefix(p, slen, "then");
        if (!kw) kw = split_kw_prefix(p, slen, "do");
        if (!kw) kw = split_kw_prefix(p, slen, "else");
        if (kw && ecount + 1 < SH_MAX_STMTS) {
            add_stmt(src, off, off + (size_t)kw, expanded, &ecount);
            add_stmt(src, off + (size_t)kw, off + slen, expanded, &ecount);
        } else {
            expanded[ecount++] = stmts[k];
        }
    }
    for (int k = 0; k < ecount; k++) stmts[k] = expanded[k];
    return ecount;
}

/* ---------------- Исполнитель скрипта (if / while / for) ---------------- */

enum {
    SH_BLK_IF = 1,
    SH_BLK_WHILE,
    SH_BLK_FOR
};

typedef struct {
    int type;
    int active;       /* исполняется ли текущая ветка */
    int parent_active;
    int cond_matched; /* для if/elif: была ли уже выполнена ветка */
    int breaking;     /* для while/for: вызван break */
    int start_pc;     /* pc оператора while/for */
    int body_pc;      /* pc первого оператора после do */
    /* для for: */
    char for_var[SH_VAR_NAME_MAX];
    char for_items[SH_FOR_ITEMS_MAX];
    char *for_ptrs[SH_MAX_ARGS];
    int  for_count;
    int  for_idx;
} sh_blk_t;

static int stmt_is_kw(const char *s, const char *kw) {
    size_t n = sh_strlen(kw);
    return sh_strncmp(s, kw, n) == 0 && (s[n] == '\0' || sh_is_space(s[n]));
}

static const char *stmt_after_kw(const char *s, const char *kw) {
    const char *p = s + sh_strlen(kw);
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

/* Разбирает заголовок "for VAR in item1 item2 ..." */
static int parse_for_header(sh_env_t *env, const char *rest, sh_blk_t *blk) {
    const char *p = rest;
    size_t vn = 0;
    while (*p && !sh_is_space(*p)) {
        if (vn + 1 < sizeof(blk->for_var)) blk->for_var[vn++] = *p;
        p++;
    }
    blk->for_var[vn] = '\0';
    while (*p == ' ' || *p == '\t') p++;

    if (!stmt_is_kw(p, "in")) {
        blk->for_count = 0;
        return -1;
    }
    p = stmt_after_kw(p, "in");
    blk->for_count = sh_parse_args(env, p, blk->for_items, sizeof(blk->for_items),
                                   blk->for_ptrs, SH_MAX_ARGS);
    blk->for_idx = 0;
    return 0;
}

int sh_eval_line(sh_env_t *env, const char *line) {
    if (!env || !line) return 0;
    return sh_run_string(env, "sh", line, sh_strlen(line), env->argc, env->argv);
}

int sh_run_string(sh_env_t *env, const char *script_name, const char *src, size_t len,
                  int argc, const char **argv) {
    if (!env || !src) return 0;

    const char *saved_argv[1] = { script_name ? script_name : "sh" };
    int prev_argc = env->argc;
    const char **prev_argv = env->argv;
    if (argc > 0 && argv) {
        env->argc = argc;
        env->argv = argv;
    } else if (!env->argv) {
        env->argc = 1;
        env->argv = saved_argv;
    }

    sh_span_t stmts[SH_MAX_STMTS];
    int nstmts = parse_statements(src, len, stmts);

    sh_blk_t stack[SH_MAX_DEPTH];
    int sp = 0;
    char line[SH_LINE_MAX];

    for (int pc = 0; pc < nstmts && !env->exit_requested; pc++) {
        if (env->check_cancel && env->check_cancel(env->user)) {
            env->last_status = 130;
            break;
        }

        size_t slen = stmts[pc].len;
        if (slen >= sizeof(line)) slen = sizeof(line) - 1;
        for (size_t i = 0; i < slen; i++) line[i] = src[stmts[pc].off + i];
        line[slen] = '\0';

        int parent_active = (sp == 0) ? 1 : stack[sp - 1].active;

        if (stmt_is_kw(line, "if")) {
            if (sp >= SH_MAX_DEPTH) { sh_err(env, "слишком глубокая вложенность", 0); break; }
            sh_blk_t *b = &stack[sp++];
            b->type = SH_BLK_IF;
            b->parent_active = parent_active;
            b->cond_matched = 0;
            b->active = 0;
            if (parent_active) {
                int rc = exec_and_or(env, stmt_after_kw(line, "if"));
                b->active = (rc == 0);
                b->cond_matched = b->active;
            }
            continue;
        }

        if (stmt_is_kw(line, "then")) {
            continue;
        }

        if (stmt_is_kw(line, "elif")) {
            if (sp == 0 || stack[sp - 1].type != SH_BLK_IF) {
                sh_err(env, "лишний elif", 0);
                env->last_status = 2;
                break;
            }
            sh_blk_t *b = &stack[sp - 1];
            if (!b->parent_active || b->cond_matched) {
                b->active = 0;
            } else {
                int rc = exec_and_or(env, stmt_after_kw(line, "elif"));
                b->active = (rc == 0);
                b->cond_matched = b->active;
            }
            continue;
        }

        if (stmt_is_kw(line, "else")) {
            if (sp == 0 || stack[sp - 1].type != SH_BLK_IF) {
                sh_err(env, "лишний else", 0);
                env->last_status = 2;
                break;
            }
            sh_blk_t *b = &stack[sp - 1];
            b->active = (b->parent_active && !b->cond_matched) ? 1 : 0;
            b->cond_matched = 1;
            continue;
        }

        if (stmt_is_kw(line, "fi")) {
            if (sp == 0 || stack[sp - 1].type != SH_BLK_IF) {
                sh_err(env, "лишний fi", 0);
                env->last_status = 2;
                break;
            }
            sp--;
            continue;
        }

        if (stmt_is_kw(line, "while")) {
            if (sp >= SH_MAX_DEPTH) { sh_err(env, "слишком глубокая вложенность", 0); break; }
            sh_blk_t *b = &stack[sp++];
            b->type = SH_BLK_WHILE;
            b->parent_active = parent_active;
            b->breaking = 0;
            b->start_pc = pc;
            b->body_pc = pc + 1;
            b->active = 0;
            if (parent_active) {
                int rc = exec_and_or(env, stmt_after_kw(line, "while"));
                b->active = (rc == 0);
            }
            continue;
        }

        if (stmt_is_kw(line, "for")) {
            if (sp >= SH_MAX_DEPTH) { sh_err(env, "слишком глубокая вложенность", 0); break; }
            sh_blk_t *b = &stack[sp++];
            b->type = SH_BLK_FOR;
            b->parent_active = parent_active;
            b->breaking = 0;
            b->start_pc = pc;
            b->body_pc = pc + 1;
            b->active = 0;
            b->for_count = 0;
            b->for_idx = 0;
            if (parent_active) {
                if (parse_for_header(env, stmt_after_kw(line, "for"), b) == 0 && b->for_count > 0) {
                    sh_set_var(env, b->for_var, b->for_ptrs[0]);
                    b->active = 1;
                }
            }
            continue;
        }

        if (stmt_is_kw(line, "do")) {
            if (sp > 0 && (stack[sp - 1].type == SH_BLK_WHILE || stack[sp - 1].type == SH_BLK_FOR))
                stack[sp - 1].body_pc = pc + 1;
            continue;
        }

        if (stmt_is_kw(line, "done")) {
            if (sp == 0 || (stack[sp - 1].type != SH_BLK_WHILE && stack[sp - 1].type != SH_BLK_FOR)) {
                sh_err(env, "лишний done", 0);
                env->last_status = 2;
                break;
            }
            sh_blk_t *b = &stack[sp - 1];
            if (b->type == SH_BLK_WHILE) {
                if (b->active && !b->breaking) {
                    /* Повторяем проверку while-условия */
                    sp--;
                    pc = b->start_pc - 1;
                } else {
                    sp--;
                }
            } else {
                if (b->active && !b->breaking && b->for_idx + 1 < b->for_count) {
                    b->for_idx++;
                    sh_set_var(env, b->for_var, b->for_ptrs[b->for_idx]);
                    pc = b->body_pc - 1;
                } else {
                    sp--;
                }
            }
            continue;
        }

        if (!parent_active)
            continue;

        if (stmt_is_kw(line, "break")) {
            int lp = sp - 1;
            while (lp >= 0 && stack[lp].type == SH_BLK_IF) {
                stack[lp].active = 0;
                lp--;
            }
            if (lp >= 0) {
                stack[lp].active = 0;
                stack[lp].breaking = 1;
            }
            continue;
        }

        if (stmt_is_kw(line, "continue")) {
            int lp = sp - 1;
            while (lp >= 0 && stack[lp].type == SH_BLK_IF) lp--;
            if (lp >= 0) {
                sh_blk_t *b = &stack[lp];
                if (b->type == SH_BLK_WHILE) {
                    sp = lp;
                    pc = b->start_pc - 1;
                } else if (b->type == SH_BLK_FOR) {
                    if (b->for_idx + 1 < b->for_count) {
                        b->for_idx++;
                        sh_set_var(env, b->for_var, b->for_ptrs[b->for_idx]);
                        sp = lp + 1;
                        pc = b->body_pc - 1;
                    } else {
                        for (int k = lp; k < sp; k++) stack[k].active = 0;
                        b->breaking = 1;
                    }
                }
            }
            continue;
        }

        exec_and_or(env, line);
    }

    int rc = env->exit_requested ? env->exit_code : env->last_status;
    env->argc = prev_argc;
    env->argv = prev_argv;
    return rc;
}

static char g_sh_file_buf[SH_SCRIPT_MAX + 1];

int sh_run_file(sh_env_t *env, const char *path, int argc, const char **argv) {
    if (!env || !path) return 127;
    const ramfs_file_t *f = ramfs_lookup(path);
    if (!f || f->is_dir) {
        sh_err(env, "файл не найден: ", path);
        return 127;
    }
    long r = ramfs_read(path, 0, g_sh_file_buf, SH_SCRIPT_MAX);
    if (r < 0) {
        sh_err(env, "ошибка чтения: ", path);
        return 127;
    }
    g_sh_file_buf[r] = '\0';
    env->exit_requested = 0;
    env->exit_code = 0;
    return sh_run_string(env, path, g_sh_file_buf, (size_t)r, argc, argv);
}

int sh_is_script_file(const char *path) {
    if (!path) return 0;
    const ramfs_file_t *f = ramfs_lookup(path);
    if (!f || f->is_dir) return 0;

    size_t len = sh_strlen(path);
    if (len >= 3 && path[len - 3] == '.' && path[len - 2] == 's' && path[len - 1] == 'h')
        return 1;

    char hdr[2];
    long r = ramfs_read(path, 0, hdr, 2);
    if (r == 2 && hdr[0] == '#' && hdr[1] == '!')
        return 1;
    return 0;
}
