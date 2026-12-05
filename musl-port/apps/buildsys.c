/* apps/buildsys.c — встроенные системы сборки ninja и cmake для proshivkaOS. */
#include "buildsys.h"
#include "ramfs.h"

/* ---------------- Вспомогательные функции без libc ---------------- */

static size_t bs_strlen(const char *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

static int bs_strcmp(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

static int bs_strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i] || !a[i])
            return (unsigned char)a[i] - (unsigned char)b[i];
    }
    return 0;
}

static int bs_strcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return (unsigned char)ca - (unsigned char)cb;
        a++; b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static void bs_strcpy(char *dst, const char *src, size_t max) {
    if (!max) return;
    size_t i = 0;
    while (src && src[i] && i + 1 < max) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void bs_strcat(char *dst, const char *src, size_t max) {
    size_t len = bs_strlen(dst);
    if (len >= max) return;
    bs_strcpy(dst + len, src, max - len);
}

static int bs_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int bs_is_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int bs_is_alnum(char c) {
    return bs_is_alpha(c) || (c >= '0' && c <= '9');
}

static int bs_ends_with(const char *s, const char *sfx) {
    size_t sl = bs_strlen(s), xl = bs_strlen(sfx);
    if (sl < xl) return 0;
    return bs_strcmp(s + sl - xl, sfx) == 0;
}

static int bs_is_cxx_file(const char *s) {
    return bs_ends_with(s, ".cpp") || bs_ends_with(s, ".cc") || bs_ends_with(s, ".cxx");
}

static void bs_print(const buildsys_ctx_t *ctx, const char *s) {
    if (ctx && ctx->print && s) ctx->print(ctx->user, s);
}

static void bs_itoa(int v, char *buf, size_t max) {
    if (!max) return;
    char tmp[16];
    int n = 0;
    unsigned int uv = (v < 0) ? (unsigned int)(-(long)v) : (unsigned int)v;
    if (uv == 0) tmp[n++] = '0';
    while (uv > 0 && n < (int)sizeof(tmp)) {
        tmp[n++] = (char)('0' + (uv % 10));
        uv /= 10;
    }
    size_t pos = 0;
    if (v < 0 && pos + 1 < max) buf[pos++] = '-';
    while (n > 0 && pos + 1 < max) buf[pos++] = tmp[--n];
    buf[pos] = '\0';
}

static void bs_u32_hex(uint32_t v, char out[9]) {
    static const char hex[] = "0123456789abcdef";
    for (int i = 7; i >= 0; i--) {
        out[i] = hex[v & 0xF];
        v >>= 4;
    }
    out[8] = '\0';
}

static void bs_join_path(const char *base, const char *rel, char *out, size_t max) {
    char full[2 * RAMFS_MAX_PATH_LEN];
    size_t n = 0;

    if (!rel || !rel[0]) {
        bs_strcpy(out, base && base[0] ? base : "/", max);
        return;
    }
    if (rel[0] == '/') {
        bs_strcpy(full, rel, sizeof(full));
    } else {
        const char *b = (base && base[0]) ? base : "/";
        for (size_t i = 0; b[i] && n + 2 < sizeof(full); i++) full[n++] = b[i];
        full[n++] = '/';
        for (size_t i = 0; rel[i] && n + 1 < sizeof(full); i++) full[n++] = rel[i];
        full[n] = '\0';
    }

    size_t len = 1;
    out[0] = '/';
    out[1] = '\0';

    size_t i = 0;
    while (full[i]) {
        while (full[i] == '/') i++;
        size_t start = i;
        while (full[i] && full[i] != '/') i++;
        size_t sl = i - start;
        if (sl == 0) break;
        if (sl == 1 && full[start] == '.') continue;
        if (sl == 2 && full[start] == '.' && full[start + 1] == '.') {
            while (len > 1 && out[len - 1] != '/') len--;
            if (len > 1) len--;
            out[len] = '\0';
            continue;
        }
        if (len + (len > 1 ? 1 : 0) + sl >= max) break;
        if (len > 1) out[len++] = '/';
        for (size_t k = 0; k < sl; k++) out[len++] = full[start + k];
        out[len] = '\0';
    }
}

static void bs_mkdir_p(const char *dir) {
    if (!dir || dir[0] != '/') return;
    char tmp[RAMFS_MAX_PATH_LEN];
    size_t n = 0;
    for (size_t i = 0; dir[i] && n + 1 < sizeof(tmp); i++) {
        tmp[n++] = dir[i];
        if (dir[i] == '/' && n > 1) {
            tmp[n - 1] = '\0';
            ramfs_mkdir(tmp);
            tmp[n - 1] = '/';
        }
    }
    tmp[n] = '\0';
    if (n > 1) ramfs_mkdir(tmp);
}

/* ============================================================================
 *  NINJA
 * ============================================================================ */

#define NINJA_MAX_VARS     32
#define NINJA_VAR_NAME     32
#define NINJA_VAR_VAL      160
#define NINJA_MAX_RULES    16
#define NINJA_RULE_NAME    24
#define NINJA_RULE_CMD     224
#define NINJA_RULE_DESC    96
#define NINJA_MAX_BUILDS   48
#define NINJA_MAX_DEFAULTS 8

typedef struct {
    char name[NINJA_VAR_NAME];
    char val[NINJA_VAR_VAL];
    int  used;
} ninja_var_t;

typedef struct {
    char name[NINJA_RULE_NAME];
    char cmd[NINJA_RULE_CMD];
    char desc[NINJA_RULE_DESC];
    int  used;
} ninja_rule_t;

typedef struct {
    char out[RAMFS_MAX_PATH_LEN];
    char rule[NINJA_RULE_NAME];
    char inputs[256];
    char implicit[128];
    int  state; /* 0 = unvisited, 1 = visiting, 2 = done */
} ninja_build_t;

typedef struct {
    char hash[9];
    char out[RAMFS_MAX_PATH_LEN];
    int  used;
} ninja_log_entry_t;

typedef struct {
    ninja_var_t   vars[NINJA_MAX_VARS];
    ninja_rule_t  rules[NINJA_MAX_RULES];
    ninja_build_t builds[NINJA_MAX_BUILDS];
    int           nbuilds;
    char          defaults[NINJA_MAX_DEFAULTS][RAMFS_MAX_PATH_LEN];
    int           ndefaults;
    ninja_log_entry_t log[NINJA_MAX_BUILDS];
    int           nlog;
} ninja_state_t;

static ninja_state_t g_ninja;
static char g_bs_file_buf[RAMFS_MAX_FILE_SIZE + 1];
static char g_unity_buf[RAMFS_MAX_FILE_SIZE];

static void ninja_set_var(const char *name, const char *val) {
    for (int i = 0; i < NINJA_MAX_VARS; i++) {
        if (g_ninja.vars[i].used && bs_strcmp(g_ninja.vars[i].name, name) == 0) {
            bs_strcpy(g_ninja.vars[i].val, val, NINJA_VAR_VAL);
            return;
        }
    }
    for (int i = 0; i < NINJA_MAX_VARS; i++) {
        if (!g_ninja.vars[i].used) {
            g_ninja.vars[i].used = 1;
            bs_strcpy(g_ninja.vars[i].name, name, NINJA_VAR_NAME);
            bs_strcpy(g_ninja.vars[i].val, val, NINJA_VAR_VAL);
            return;
        }
    }
}

static const char *ninja_get_var(const char *name, const char *in_val, const char *out_val) {
    if (bs_strcmp(name, "in") == 0 && in_val) return in_val;
    if (bs_strcmp(name, "out") == 0 && out_val) return out_val;
    for (int i = 0; i < NINJA_MAX_VARS; i++) {
        if (g_ninja.vars[i].used && bs_strcmp(g_ninja.vars[i].name, name) == 0)
            return g_ninja.vars[i].val;
    }
    return "";
}

static void ninja_expand(const char *in, char *out, size_t max,
                         const char *in_val, const char *out_val) {
    size_t pos = 0;
    const char *p = in;
    while (*p && pos + 1 < max) {
        if (*p == '$') {
            p++;
            if (*p == '$') { out[pos++] = '$'; p++; continue; }
            if (*p == ' ' || *p == ':' || *p == '\n') { out[pos++] = *p++; continue; }
            char name[NINJA_VAR_NAME];
            size_t n = 0;
            if (*p == '{') {
                p++;
                while (*p && *p != '}') {
                    if (n + 1 < sizeof(name)) name[n++] = *p;
                    p++;
                }
                if (*p == '}') p++;
            } else {
                while (bs_is_alnum(*p)) {
                    if (n + 1 < sizeof(name)) name[n++] = *p;
                    p++;
                }
            }
            name[n] = '\0';
            const char *v = ninja_get_var(name, in_val, out_val);
            while (*v && pos + 1 < max) out[pos++] = *v++;
            continue;
        }
        out[pos++] = *p++;
    }
    out[pos] = '\0';
}

static ninja_rule_t *ninja_find_rule(const char *name) {
    for (int i = 0; i < NINJA_MAX_RULES; i++) {
        if (g_ninja.rules[i].used && bs_strcmp(g_ninja.rules[i].name, name) == 0)
            return &g_ninja.rules[i];
    }
    return 0;
}

static ninja_rule_t *ninja_add_rule(const char *name) {
    ninja_rule_t *r = ninja_find_rule(name);
    if (r) return r;
    for (int i = 0; i < NINJA_MAX_RULES; i++) {
        if (!g_ninja.rules[i].used) {
            g_ninja.rules[i].used = 1;
            bs_strcpy(g_ninja.rules[i].name, name, NINJA_RULE_NAME);
            g_ninja.rules[i].cmd[0] = '\0';
            g_ninja.rules[i].desc[0] = '\0';
            return &g_ninja.rules[i];
        }
    }
    return 0;
}

static int ninja_parse(const char *src, size_t len) {
    size_t i = 0;
    ninja_rule_t *cur_rule = 0;

    while (i < len) {
        size_t lstart = i;
        while (i < len && src[i] != '\n') i++;
        size_t lend = i;
        if (i < len && src[i] == '\n') i++;

        /* Склеиваем строки с завершающим '$' */
        char line[512];
        size_t lp = 0;
        for (;;) {
            size_t seg_end = lend;
            while (seg_end > lstart && src[seg_end - 1] == '\r') seg_end--;
            int cont = (seg_end > lstart && src[seg_end - 1] == '$');
            if (cont) seg_end--;
            for (size_t k = lstart; k < seg_end && lp + 1 < sizeof(line); k++)
                line[lp++] = src[k];
            if (!cont || i >= len) break;
            lstart = i;
            while (i < len && src[i] != '\n') i++;
            lend = i;
            if (i < len && src[i] == '\n') i++;
            while (lstart < lend && (src[lstart] == ' ' || src[lstart] == '\t')) lstart++;
        }
        line[lp] = '\0';

        int indented = (line[0] == ' ' || line[0] == '\t');
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#') continue;

        if (indented && cur_rule) {
            if (bs_strncmp(p, "command", 7) == 0 && (p[7] == ' ' || p[7] == '=')) {
                p += 7;
                while (*p == ' ' || *p == '\t' || *p == '=') p++;
                bs_strcpy(cur_rule->cmd, p, NINJA_RULE_CMD);
            } else if (bs_strncmp(p, "description", 11) == 0 && (p[11] == ' ' || p[11] == '=')) {
                p += 11;
                while (*p == ' ' || *p == '\t' || *p == '=') p++;
                bs_strcpy(cur_rule->desc, p, NINJA_RULE_DESC);
            }
            continue;
        }
        cur_rule = 0;

        if (bs_strncmp(p, "rule ", 5) == 0) {
            p += 5;
            while (*p == ' ') p++;
            char rname[NINJA_RULE_NAME];
            size_t rn = 0;
            while (*p && !bs_is_space(*p) && rn + 1 < sizeof(rname)) rname[rn++] = *p++;
            rname[rn] = '\0';
            cur_rule = ninja_add_rule(rname);
            continue;
        }

        if (bs_strncmp(p, "build ", 6) == 0) {
            if (g_ninja.nbuilds >= NINJA_MAX_BUILDS) continue;
            p += 6;
            while (*p == ' ') p++;

            char raw_out[RAMFS_MAX_PATH_LEN];
            size_t on = 0;
            while (*p && *p != ':' && !bs_is_space(*p) && on + 1 < sizeof(raw_out))
                raw_out[on++] = *p++;
            raw_out[on] = '\0';

            while (*p && *p != ':') p++;
            if (*p != ':') continue;
            p++;
            while (*p == ' ') p++;

            char raw_rule[NINJA_RULE_NAME];
            size_t rn = 0;
            while (*p && !bs_is_space(*p) && rn + 1 < sizeof(raw_rule))
                raw_rule[rn++] = *p++;
            raw_rule[rn] = '\0';
            while (*p == ' ') p++;

            /* Разделяем явные входы и | неявные */
            char raw_in[256];
            char raw_imp[128];
            size_t in_n = 0, imp_n = 0;
            int in_imp = 0;
            while (*p) {
                if (!in_imp && *p == '|') {
                    in_imp = 1;
                    p++;
                    while (*p == ' ') p++;
                    continue;
                }
                if (!in_imp) {
                    if (in_n + 1 < sizeof(raw_in)) raw_in[in_n++] = *p;
                } else {
                    if (imp_n + 1 < sizeof(raw_imp)) raw_imp[imp_n++] = *p;
                }
                p++;
            }
            while (in_n > 0 && raw_in[in_n - 1] == ' ') in_n--;
            while (imp_n > 0 && raw_imp[imp_n - 1] == ' ') imp_n--;
            raw_in[in_n] = '\0';
            raw_imp[imp_n] = '\0';

            ninja_build_t *b = &g_ninja.builds[g_ninja.nbuilds++];
            ninja_expand(raw_out, b->out, sizeof(b->out), 0, 0);
            bs_strcpy(b->rule, raw_rule, sizeof(b->rule));
            ninja_expand(raw_in, b->inputs, sizeof(b->inputs), 0, 0);
            ninja_expand(raw_imp, b->implicit, sizeof(b->implicit), 0, 0);
            b->state = 0;
            continue;
        }

        if (bs_strncmp(p, "default ", 8) == 0) {
            p += 8;
            while (*p) {
                while (*p == ' ') p++;
                if (!*p) break;
                char tok[RAMFS_MAX_PATH_LEN];
                size_t tn = 0;
                while (*p && !bs_is_space(*p) && tn + 1 < sizeof(tok)) tok[tn++] = *p++;
                tok[tn] = '\0';
                if (g_ninja.ndefaults < NINJA_MAX_DEFAULTS)
                    ninja_expand(tok, g_ninja.defaults[g_ninja.ndefaults++], RAMFS_MAX_PATH_LEN, 0, 0);
            }
            continue;
        }

        /* Переменная: name = val */
        char *eq = p;
        while (*eq && *eq != '=' && !bs_is_space(*eq)) eq++;
        char *eq2 = eq;
        while (*eq2 == ' ' || *eq2 == '\t') eq2++;
        if (*eq2 == '=') {
            char vname[NINJA_VAR_NAME];
            size_t vn = (size_t)(eq - p);
            if (vn >= sizeof(vname)) vn = sizeof(vname) - 1;
            for (size_t k = 0; k < vn; k++) vname[k] = p[k];
            vname[vn] = '\0';
            eq2++;
            while (*eq2 == ' ' || *eq2 == '\t') eq2++;
            char exp_val[NINJA_VAR_VAL];
            ninja_expand(eq2, exp_val, sizeof(exp_val), 0, 0);
            ninja_set_var(vname, exp_val);
        }
    }
    return 0;
}

static uint32_t fnv1a_step(uint32_t h, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        h ^= data[i];
        h *= 16777619u;
    }
    return h;
}

static void ninja_compute_hash(const char *build_dir, const ninja_build_t *b,
                               const char *cmd, char hash_out[9]) {
    uint32_t h = 2166136261u;
    h = fnv1a_step(h, (const uint8_t *)cmd, bs_strlen(cmd));

    const char *lists[2] = { b->inputs, b->implicit };
    for (int li = 0; li < 2; li++) {
        const char *p = lists[li];
        while (*p) {
            while (*p == ' ') p++;
            if (!*p) break;
            char tok[RAMFS_MAX_PATH_LEN];
            size_t tn = 0;
            while (*p && !bs_is_space(*p) && tn + 1 < sizeof(tok)) tok[tn++] = *p++;
            tok[tn] = '\0';

            char full[RAMFS_MAX_PATH_LEN];
            bs_join_path(build_dir, tok, full, sizeof(full));
            const ramfs_file_t *f = ramfs_lookup(full);
            if (f && !f->is_dir) {
                uint8_t chunk[256];
                size_t off = 0;
                for (;;) {
                    long r = ramfs_read(full, off, chunk, sizeof(chunk));
                    if (r <= 0) break;
                    h = fnv1a_step(h, chunk, (size_t)r);
                    off += (size_t)r;
                }
            } else {
                h ^= 0xDEAD0001u;
            }
        }
    }
    bs_u32_hex(h, hash_out);
}

static void ninja_load_log(const char *log_path) {
    g_ninja.nlog = 0;
    long r = ramfs_read(log_path, 0, g_bs_file_buf, RAMFS_MAX_FILE_SIZE);
    if (r <= 0) return;
    g_bs_file_buf[r] = '\0';

    const char *p = g_bs_file_buf;
    while (*p && g_ninja.nlog < NINJA_MAX_BUILDS) {
        while (*p == '\n' || *p == '\r') p++;
        if (!*p) break;
        char h[9];
        size_t hn = 0;
        while (*p && *p != ' ' && *p != '\n' && hn < 8) h[hn++] = *p++;
        h[hn] = '\0';
        while (*p == ' ') p++;
        char out[RAMFS_MAX_PATH_LEN];
        size_t on = 0;
        while (*p && *p != '\n' && *p != '\r' && on + 1 < sizeof(out)) out[on++] = *p++;
        out[on] = '\0';
        if (hn == 8 && on > 0) {
            ninja_log_entry_t *e = &g_ninja.log[g_ninja.nlog++];
            e->used = 1;
            bs_strcpy(e->hash, h, sizeof(e->hash));
            bs_strcpy(e->out, out, sizeof(e->out));
        }
    }
}

static void ninja_save_log(const char *log_path) {
    size_t pos = 0;
    for (int i = 0; i < g_ninja.nlog; i++) {
        if (!g_ninja.log[i].used) continue;
        const char *h = g_ninja.log[i].hash;
        const char *o = g_ninja.log[i].out;
        size_t hl = bs_strlen(h), ol = bs_strlen(o);
        if (pos + hl + 1 + ol + 1 >= RAMFS_MAX_FILE_SIZE) break;
        for (size_t k = 0; k < hl; k++) g_bs_file_buf[pos++] = h[k];
        g_bs_file_buf[pos++] = ' ';
        for (size_t k = 0; k < ol; k++) g_bs_file_buf[pos++] = o[k];
        g_bs_file_buf[pos++] = '\n';
    }
    ramfs_touch(log_path);
    ramfs_write(log_path, g_bs_file_buf, pos);
}

static const char *ninja_log_find(const char *out) {
    for (int i = 0; i < g_ninja.nlog; i++) {
        if (g_ninja.log[i].used && bs_strcmp(g_ninja.log[i].out, out) == 0)
            return g_ninja.log[i].hash;
    }
    return 0;
}

static void ninja_log_update(const char *out, const char *hash) {
    for (int i = 0; i < g_ninja.nlog; i++) {
        if (g_ninja.log[i].used && bs_strcmp(g_ninja.log[i].out, out) == 0) {
            bs_strcpy(g_ninja.log[i].hash, hash, 9);
            return;
        }
    }
    if (g_ninja.nlog < NINJA_MAX_BUILDS) {
        ninja_log_entry_t *e = &g_ninja.log[g_ninja.nlog++];
        e->used = 1;
        bs_strcpy(e->out, out, RAMFS_MAX_PATH_LEN);
        bs_strcpy(e->hash, hash, 9);
    }
}

static int ninja_find_build_for(const char *target) {
    for (int i = 0; i < g_ninja.nbuilds; i++) {
        if (bs_strcmp(g_ninja.builds[i].out, target) == 0)
            return i;
    }
    return -1;
}

/* Встроенная команда unity <out.c> <in1.c> <in2.c> ... */
static int ninja_run_unity(const buildsys_ctx_t *ctx, const char *build_dir, char *cmd) {
    char *p = cmd + 5;
    while (*p == ' ') p++;
    if (!*p) return 1;

    char out_tok[RAMFS_MAX_PATH_LEN];
    size_t on = 0;
    while (*p && !bs_is_space(*p) && on + 1 < sizeof(out_tok)) out_tok[on++] = *p++;
    out_tok[on] = '\0';

    char out_path[RAMFS_MAX_PATH_LEN];
    bs_join_path(build_dir, out_tok, out_path, sizeof(out_path));

    size_t pos = 0;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        char in_tok[RAMFS_MAX_PATH_LEN];
        size_t in_n = 0;
        while (*p && !bs_is_space(*p) && in_n + 1 < sizeof(in_tok)) in_tok[in_n++] = *p++;
        in_tok[in_n] = '\0';

        char in_path[RAMFS_MAX_PATH_LEN];
        bs_join_path(build_dir, in_tok, in_path, sizeof(in_path));
        long r = ramfs_read(in_path, 0, g_unity_buf + pos, sizeof(g_unity_buf) - pos - 2);
        if (r < 0) {
            bs_print(ctx, "ninja: unity: не найден файл ");
            bs_print(ctx, in_path);
            bs_print(ctx, "\n");
            return 1;
        }
        pos += (size_t)r;
        if (pos > 0 && g_unity_buf[pos - 1] != '\n' && pos + 1 < sizeof(g_unity_buf))
            g_unity_buf[pos++] = '\n';
    }
    ramfs_touch(out_path);
    if (ramfs_write(out_path, g_unity_buf, pos) != 0) return 1;
    return 0;
}

/* Переписывает относительные пути в inputs/out относительно build_dir, если build_dir != cwd */
static void ninja_prefix_paths(const char *build_dir, const char *list, char *out, size_t max) {
    size_t pos = 0;
    const char *p = list;
    int first = 1;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        char tok[RAMFS_MAX_PATH_LEN];
        size_t tn = 0;
        while (*p && !bs_is_space(*p) && tn + 1 < sizeof(tok)) tok[tn++] = *p++;
        tok[tn] = '\0';

        char full[RAMFS_MAX_PATH_LEN];
        bs_join_path(build_dir, tok, full, sizeof(full));
        if (!first && pos + 1 < max) out[pos++] = ' ';
        first = 0;
        for (size_t k = 0; full[k] && pos + 1 < max; k++) out[pos++] = full[k];
    }
    out[pos] = '\0';
}

static int ninja_build_edge(const buildsys_ctx_t *ctx, const char *build_dir,
                            int idx, int verbose, int *steps_done) {
    ninja_build_t *b = &g_ninja.builds[idx];
    if (b->state == 2) return 0;
    if (b->state == 1) {
        bs_print(ctx, "ninja: циклическая зависимость: ");
        bs_print(ctx, b->out);
        bs_print(ctx, "\n");
        return 1;
    }
    if (ctx->check_cancel && ctx->check_cancel(ctx->user)) return 130;

    b->state = 1;

    /* Сначала собираем зависимости (inputs + implicit), если для них есть build-правила */
    const char *lists[2] = { b->inputs, b->implicit };
    for (int li = 0; li < 2; li++) {
        const char *p = lists[li];
        while (*p) {
            while (*p == ' ') p++;
            if (!*p) break;
            char dep[RAMFS_MAX_PATH_LEN];
            size_t dn = 0;
            while (*p && !bs_is_space(*p) && dn + 1 < sizeof(dep)) dep[dn++] = *p++;
            dep[dn] = '\0';
            int dep_idx = ninja_find_build_for(dep);
            if (dep_idx >= 0) {
                int rc = ninja_build_edge(ctx, build_dir, dep_idx, verbose, steps_done);
                if (rc != 0) return rc;
            }
        }
    }

    if (bs_strcmp(b->rule, "phony") == 0) {
        b->state = 2;
        return 0;
    }

    ninja_rule_t *r = ninja_find_rule(b->rule);
    if (!r) {
        bs_print(ctx, "ninja: неизвестное правило: ");
        bs_print(ctx, b->rule);
        bs_print(ctx, "\n");
        return 1;
    }

    char abs_in[256], abs_out[RAMFS_MAX_PATH_LEN];
    ninja_prefix_paths(build_dir, b->inputs, abs_in, sizeof(abs_in));
    bs_join_path(build_dir, b->out, abs_out, sizeof(abs_out));

    char cmd[NINJA_RULE_CMD];
    ninja_expand(r->cmd, cmd, sizeof(cmd), abs_in, abs_out);

    char cur_hash[9];
    ninja_compute_hash(build_dir, b, cmd, cur_hash);
    const char *old_hash = ninja_log_find(b->out);

    if (ramfs_lookup(abs_out) && old_hash && bs_strcmp(old_hash, cur_hash) == 0) {
        b->state = 2;
        return 0;
    }

    if (verbose || !r->desc[0]) {
        bs_print(ctx, "[ninja] ");
        bs_print(ctx, cmd);
        bs_print(ctx, "\n");
    } else {
        char desc[NINJA_RULE_DESC];
        ninja_expand(r->desc, desc, sizeof(desc), b->inputs, b->out);
        bs_print(ctx, "[ninja] ");
        bs_print(ctx, desc);
        bs_print(ctx, "\n");
    }

    int rc = 0;
    if (bs_strncmp(cmd, "unity ", 6) == 0) {
        rc = ninja_run_unity(ctx, build_dir, cmd);
    } else if (ctx->exec_line) {
        char exec_buf[NINJA_RULE_CMD];
        bs_strcpy(exec_buf, cmd, sizeof(exec_buf));
        rc = ctx->exec_line(ctx->user, exec_buf);
    } else {
        rc = 127;
    }

    if (rc != 0) {
        bs_print(ctx, "ninja: ошибка сборки: ");
        bs_print(ctx, b->out);
        bs_print(ctx, "\n");
        return rc;
    }

    ninja_log_update(b->out, cur_hash);
    (*steps_done)++;
    b->state = 2;
    return 0;
}

int ninja_main(const buildsys_ctx_t *ctx, int argc, char **argv) {
    char build_dir[RAMFS_MAX_PATH_LEN];
    char ninja_file[RAMFS_MAX_PATH_LEN];
    const char *targets[NINJA_MAX_DEFAULTS];
    int ntargets = 0;
    int verbose = 0;
    const char *tool = 0;

    bs_strcpy(build_dir, (ctx && ctx->cwd && ctx->cwd[0]) ? ctx->cwd : "/", sizeof(build_dir));
    bs_strcpy(ninja_file, "build.ninja", sizeof(ninja_file));

    for (int i = 1; i < argc; i++) {
        if (bs_strcmp(argv[i], "-C") == 0 && i + 1 < argc) {
            bs_join_path(build_dir, argv[++i], build_dir, sizeof(build_dir));
        } else if (bs_strcmp(argv[i], "-f") == 0 && i + 1 < argc) {
            bs_strcpy(ninja_file, argv[++i], sizeof(ninja_file));
        } else if (bs_strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            tool = argv[++i];
        } else if (bs_strcmp(argv[i], "-v") == 0) {
            verbose = 1;
        } else if (bs_strcmp(argv[i], "-h") == 0 || bs_strcmp(argv[i], "--help") == 0) {
            bs_print(ctx, "использование: ninja [-C dir] [-f file] [-v] [-t clean|targets] [цели...]\n");
            return 0;
        } else if (ntargets < NINJA_MAX_DEFAULTS) {
            targets[ntargets++] = argv[i];
        }
    }

    char ninja_path[RAMFS_MAX_PATH_LEN];
    bs_join_path(build_dir, ninja_file, ninja_path, sizeof(ninja_path));

    long r = ramfs_read(ninja_path, 0, g_bs_file_buf, RAMFS_MAX_FILE_SIZE);
    if (r < 0) {
        bs_print(ctx, "ninja: файл не найден: ");
        bs_print(ctx, ninja_path);
        bs_print(ctx, "\n");
        return 1;
    }
    g_bs_file_buf[r] = '\0';

    uint8_t *zp = (uint8_t *)&g_ninja;
    for (size_t i = 0; i < sizeof(g_ninja); i++) zp[i] = 0;

    ninja_parse(g_bs_file_buf, (size_t)r);

    char log_path[RAMFS_MAX_PATH_LEN];
    bs_join_path(build_dir, ".ninja_log", log_path, sizeof(log_path));

    if (tool) {
        if (bs_strcmp(tool, "clean") == 0) {
            int removed = 0;
            for (int i = 0; i < g_ninja.nbuilds; i++) {
                char abs_out[RAMFS_MAX_PATH_LEN];
                bs_join_path(build_dir, g_ninja.builds[i].out, abs_out, sizeof(abs_out));
                if (ramfs_lookup(abs_out) && ramfs_rm(abs_out) == 0) removed++;
            }
            ramfs_rm(log_path);
            char num[16];
            bs_itoa(removed, num, sizeof(num));
            bs_print(ctx, "ninja: очищено файлов: ");
            bs_print(ctx, num);
            bs_print(ctx, "\n");
            return 0;
        }
        if (bs_strcmp(tool, "targets") == 0) {
            for (int i = 0; i < g_ninja.nbuilds; i++) {
                bs_print(ctx, g_ninja.builds[i].out);
                bs_print(ctx, ": ");
                bs_print(ctx, g_ninja.builds[i].rule);
                bs_print(ctx, "\n");
            }
            return 0;
        }
        bs_print(ctx, "ninja: неизвестный инструмент -t ");
        bs_print(ctx, tool);
        bs_print(ctx, "\n");
        return 1;
    }

    ninja_load_log(log_path);

    int steps_done = 0;
    if (ntargets > 0) {
        for (int i = 0; i < ntargets; i++) {
            int idx = ninja_find_build_for(targets[i]);
            if (idx < 0) {
                bs_print(ctx, "ninja: неизвестная цель: ");
                bs_print(ctx, targets[i]);
                bs_print(ctx, "\n");
                return 1;
            }
            int rc = ninja_build_edge(ctx, build_dir, idx, verbose, &steps_done);
            if (rc != 0) { ninja_save_log(log_path); return rc; }
        }
    } else if (g_ninja.ndefaults > 0) {
        for (int i = 0; i < g_ninja.ndefaults; i++) {
            int idx = ninja_find_build_for(g_ninja.defaults[i]);
            if (idx >= 0) {
                int rc = ninja_build_edge(ctx, build_dir, idx, verbose, &steps_done);
                if (rc != 0) { ninja_save_log(log_path); return rc; }
            }
        }
    } else {
        for (int i = 0; i < g_ninja.nbuilds; i++) {
            int rc = ninja_build_edge(ctx, build_dir, i, verbose, &steps_done);
            if (rc != 0) { ninja_save_log(log_path); return rc; }
        }
    }

    ninja_save_log(log_path);
    if (steps_done == 0)
        bs_print(ctx, "ninja: нечего собирать (всё актуально).\n");
    return 0;
}

/* ============================================================================
 *  CMAKE (генератор build.ninja из CMakeLists.txt)
 * ============================================================================ */

#define CMAKE_MAX_VARS      32
#define CMAKE_VAR_NAME      32
#define CMAKE_VAR_VAL       160
#define CMAKE_MAX_TARGETS   16
#define CMAKE_MAX_SRCS      8
#define CMAKE_MAX_LIBS      4
#define CMAKE_MAX_ARGS      24
#define CMAKE_MAX_DEPTH     8

typedef struct {
    char name[CMAKE_VAR_NAME];
    char val[CMAKE_VAR_VAL];
    int  used;
} cmake_var_t;

typedef struct {
    char name[32];
    int  is_lib;
    int  is_cxx;
    char srcs[CMAKE_MAX_SRCS][RAMFS_MAX_PATH_LEN];
    int  nsrcs;
    char libs[CMAKE_MAX_LIBS][32];
    int  nlibs;
} cmake_target_t;

typedef struct {
    cmake_var_t    vars[CMAKE_MAX_VARS];
    cmake_target_t targets[CMAKE_MAX_TARGETS];
    int            ntargets;
    char           project_name[32];
    char           src_dir[RAMFS_MAX_PATH_LEN];
    char           bin_dir[RAMFS_MAX_PATH_LEN];
    int            fatal;
} cmake_state_t;

static cmake_state_t g_cmake;
static char g_cmake_out[RAMFS_MAX_FILE_SIZE];

static void cmake_set_var(const char *name, const char *val) {
    for (int i = 0; i < CMAKE_MAX_VARS; i++) {
        if (g_cmake.vars[i].used && bs_strcmp(g_cmake.vars[i].name, name) == 0) {
            bs_strcpy(g_cmake.vars[i].val, val, CMAKE_VAR_VAL);
            return;
        }
    }
    for (int i = 0; i < CMAKE_MAX_VARS; i++) {
        if (!g_cmake.vars[i].used) {
            g_cmake.vars[i].used = 1;
            bs_strcpy(g_cmake.vars[i].name, name, CMAKE_VAR_NAME);
            bs_strcpy(g_cmake.vars[i].val, val, CMAKE_VAR_VAL);
            return;
        }
    }
}

static void cmake_unset_var(const char *name) {
    for (int i = 0; i < CMAKE_MAX_VARS; i++) {
        if (g_cmake.vars[i].used && bs_strcmp(g_cmake.vars[i].name, name) == 0) {
            g_cmake.vars[i].used = 0;
            return;
        }
    }
}

static const char *cmake_get_var(const char *name) {
    for (int i = 0; i < CMAKE_MAX_VARS; i++) {
        if (g_cmake.vars[i].used && bs_strcmp(g_cmake.vars[i].name, name) == 0)
            return g_cmake.vars[i].val;
    }
    return "";
}

static int cmake_has_var(const char *name) {
    for (int i = 0; i < CMAKE_MAX_VARS; i++) {
        if (g_cmake.vars[i].used && bs_strcmp(g_cmake.vars[i].name, name) == 0)
            return 1;
    }
    return 0;
}

static void cmake_expand(const char *in, char *out, size_t max) {
    size_t pos = 0;
    const char *p = in;
    while (*p && pos + 1 < max) {
        if (p[0] == '$' && p[1] == '{') {
            p += 2;
            char name[CMAKE_VAR_NAME];
            size_t n = 0;
            while (*p && *p != '}') {
                if (n + 1 < sizeof(name)) name[n++] = *p;
                p++;
            }
            if (*p == '}') p++;
            name[n] = '\0';
            const char *v = cmake_get_var(name);
            while (*v && pos + 1 < max) out[pos++] = *v++;
            continue;
        }
        out[pos++] = *p++;
    }
    out[pos] = '\0';
}

static cmake_target_t *cmake_find_target(const char *name) {
    for (int i = 0; i < g_cmake.ntargets; i++) {
        if (bs_strcmp(g_cmake.targets[i].name, name) == 0)
            return &g_cmake.targets[i];
    }
    return 0;
}

static int cmake_is_truthy(const char *v) {
    if (!v || !v[0]) return 0;
    if (bs_strcasecmp(v, "0") == 0 || bs_strcasecmp(v, "OFF") == 0 ||
        bs_strcasecmp(v, "NO") == 0 || bs_strcasecmp(v, "FALSE") == 0 ||
        bs_strcasecmp(v, "N") == 0)
        return 0;
    return 1;
}

static int cmake_eval_cond(int argc, char *argv[]) {
    if (argc <= 0) return 0;
    if (bs_strcasecmp(argv[0], "NOT") == 0)
        return !cmake_eval_cond(argc - 1, argv + 1);
    if (argc == 2 && bs_strcasecmp(argv[0], "DEFINED") == 0)
        return cmake_has_var(argv[1]);
    if (argc == 2 && bs_strcasecmp(argv[0], "EXISTS") == 0) {
        char p[RAMFS_MAX_PATH_LEN];
        bs_join_path(g_cmake.src_dir, argv[1], p, sizeof(p));
        return ramfs_lookup(p) != 0;
    }
    if (argc == 3) {
        if (bs_strcasecmp(argv[1], "STREQUAL") == 0)
            return bs_strcmp(argv[0], argv[2]) == 0;
        if (bs_strcasecmp(argv[1], "EQUAL") == 0) {
            int a = 0, b = 0;
            const char *pa = argv[0], *pb = argv[2];
            while (*pa >= '0' && *pa <= '9') a = a * 10 + (*pa++ - '0');
            while (*pb >= '0' && *pb <= '9') b = b * 10 + (*pb++ - '0');
            return a == b;
        }
    }
    if (argc == 1) {
        if (cmake_has_var(argv[0]))
            return cmake_is_truthy(cmake_get_var(argv[0]));
        return cmake_is_truthy(argv[0]);
    }
    return 0;
}

typedef struct {
    int type; /* 1 = if, 2 = foreach */
    int active;
    int parent_active;
    int matched;
    size_t loop_pos;
    char loop_var[CMAKE_VAR_NAME];
    char loop_items[CMAKE_MAX_ARGS][64];
    int  loop_count;
    int  loop_idx;
} cmake_blk_t;

static int glob_match(const char *pat, const char *str) {
    if (*pat == '\0') return *str == '\0';
    if (*pat == '*') {
        while (*pat == '*') pat++;
        if (*pat == '\0') return 1;
        while (*str) {
            if (glob_match(pat, str)) return 1;
            str++;
        }
        return 0;
    }
    if (*pat == *str) return glob_match(pat + 1, str + 1);
    return 0;
}

static int cmake_run_script(const buildsys_ctx_t *ctx, const char *src, size_t len) {
    size_t i = 0;
    cmake_blk_t stack[CMAKE_MAX_DEPTH];
    int sp = 0;

    while (i < len && !g_cmake.fatal) {
        while (i < len && (bs_is_space(src[i]) || src[i] == '#')) {
            if (src[i] == '#') {
                while (i < len && src[i] != '\n') i++;
            } else {
                i++;
            }
        }
        if (i >= len) break;

        /* Имя команды */
        char cmd[48];
        size_t cn = 0;
        while (i < len && (bs_is_alnum(src[i]))) {
            if (cn + 1 < sizeof(cmd)) cmd[cn++] = src[i];
            i++;
        }
        cmd[cn] = '\0';
        while (i < len && bs_is_space(src[i])) i++;
        if (i >= len || src[i] != '(') {
            while (i < len && src[i] != '\n') i++;
            continue;
        }
        i++; /* skip '(' */

        /* Читаем аргументы до парной ')' */
        char arg_buf[512];
        size_t ab_pos = 0;
        char *argv[CMAKE_MAX_ARGS];
        int argc = 0;
        int depth = 1;

        while (i < len && depth > 0) {
            while (i < len && (bs_is_space(src[i]) || src[i] == '#')) {
                if (src[i] == '#') {
                    while (i < len && src[i] != '\n') i++;
                } else {
                    i++;
                }
            }
            if (i >= len) break;
            if (src[i] == ')') { depth--; i++; break; }

            char raw_tok[192];
            size_t rn = 0;
            if (src[i] == '"') {
                i++;
                while (i < len && src[i] != '"') {
                    if (src[i] == '\\' && i + 1 < len) i++;
                    if (rn + 1 < sizeof(raw_tok)) raw_tok[rn++] = src[i];
                    i++;
                }
                if (i < len && src[i] == '"') i++;
            } else {
                while (i < len && !bs_is_space(src[i]) && src[i] != ')') {
                    if (rn + 1 < sizeof(raw_tok)) raw_tok[rn++] = src[i];
                    i++;
                }
            }
            raw_tok[rn] = '\0';

            char exp_tok[192];
            cmake_expand(raw_tok, exp_tok, sizeof(exp_tok));

            /* Разворачиваем списки из переменных (пробелы) если не в кавычках — или сохраняем как один?
             * Для set(SRCS a.c b.c) и add_executable(app ${SRCS}) удобно разбивать по пробелам,
             * кроме message(). */
            if (bs_strcasecmp(cmd, "message") == 0) {
                if (argc < CMAKE_MAX_ARGS && ab_pos + bs_strlen(exp_tok) + 1 < sizeof(arg_buf)) {
                    argv[argc++] = &arg_buf[ab_pos];
                    bs_strcpy(&arg_buf[ab_pos], exp_tok, sizeof(arg_buf) - ab_pos);
                    ab_pos += bs_strlen(exp_tok) + 1;
                }
            } else {
                const char *tp = exp_tok;
                while (*tp && argc < CMAKE_MAX_ARGS) {
                    while (*tp == ' ') tp++;
                    if (!*tp) break;
                    argv[argc++] = &arg_buf[ab_pos];
                    while (*tp && *tp != ' ' && ab_pos + 1 < sizeof(arg_buf))
                        arg_buf[ab_pos++] = *tp++;
                    arg_buf[ab_pos++] = '\0';
                }
            }
        }

        int parent_active = (sp == 0) ? 1 : stack[sp - 1].active;

        if (bs_strcasecmp(cmd, "if") == 0) {
            if (sp < CMAKE_MAX_DEPTH) {
                cmake_blk_t *b = &stack[sp++];
                b->type = 1;
                b->parent_active = parent_active;
                b->active = parent_active ? cmake_eval_cond(argc, argv) : 0;
                b->matched = b->active;
            }
            continue;
        }
        if (bs_strcasecmp(cmd, "elseif") == 0) {
            if (sp > 0 && stack[sp - 1].type == 1) {
                cmake_blk_t *b = &stack[sp - 1];
                if (!b->parent_active || b->matched) b->active = 0;
                else {
                    b->active = cmake_eval_cond(argc, argv);
                    b->matched = b->active;
                }
            }
            continue;
        }
        if (bs_strcasecmp(cmd, "else") == 0) {
            if (sp > 0 && stack[sp - 1].type == 1) {
                cmake_blk_t *b = &stack[sp - 1];
                b->active = (b->parent_active && !b->matched) ? 1 : 0;
                b->matched = 1;
            }
            continue;
        }
        if (bs_strcasecmp(cmd, "endif") == 0) {
            if (sp > 0 && stack[sp - 1].type == 1) sp--;
            continue;
        }
        if (bs_strcasecmp(cmd, "foreach") == 0) {
            if (sp < CMAKE_MAX_DEPTH) {
                cmake_blk_t *b = &stack[sp++];
                b->type = 2;
                b->parent_active = parent_active;
                b->loop_pos = i;
                b->loop_count = 0;
                b->loop_idx = 0;
                b->active = 0;
                if (parent_active && argc >= 2) {
                    bs_strcpy(b->loop_var, argv[0], CMAKE_VAR_NAME);
                    for (int k = 1; k < argc && b->loop_count < CMAKE_MAX_ARGS; k++)
                        bs_strcpy(b->loop_items[b->loop_count++], argv[k], 64);
                    if (b->loop_count > 0) {
                        cmake_set_var(b->loop_var, b->loop_items[0]);
                        b->active = 1;
                    }
                }
            }
            continue;
        }
        if (bs_strcasecmp(cmd, "endforeach") == 0) {
            if (sp > 0 && stack[sp - 1].type == 2) {
                cmake_blk_t *b = &stack[sp - 1];
                if (b->active && b->loop_idx + 1 < b->loop_count) {
                    b->loop_idx++;
                    cmake_set_var(b->loop_var, b->loop_items[b->loop_idx]);
                    i = b->loop_pos;
                } else {
                    sp--;
                }
            }
            continue;
        }

        if (!parent_active) continue;

        if (bs_strcasecmp(cmd, "cmake_minimum_required") == 0 ||
            bs_strcasecmp(cmd, "include_directories") == 0 ||
            bs_strcasecmp(cmd, "add_definitions") == 0 ||
            bs_strcasecmp(cmd, "target_include_directories") == 0) {
            continue;
        }
        if (bs_strcasecmp(cmd, "project") == 0 && argc >= 1) {
            bs_strcpy(g_cmake.project_name, argv[0], sizeof(g_cmake.project_name));
            cmake_set_var("PROJECT_NAME", argv[0]);
            continue;
        }
        if (bs_strcasecmp(cmd, "set") == 0 && argc >= 1) {
            char joined[CMAKE_VAR_VAL];
            joined[0] = '\0';
            for (int k = 1; k < argc; k++) {
                if (k > 1) bs_strcat(joined, " ", sizeof(joined));
                bs_strcat(joined, argv[k], sizeof(joined));
            }
            cmake_set_var(argv[0], joined);
            continue;
        }
        if (bs_strcasecmp(cmd, "unset") == 0 && argc >= 1) {
            cmake_unset_var(argv[0]);
            continue;
        }
        if (bs_strcasecmp(cmd, "file") == 0 && argc >= 3 && bs_strcasecmp(argv[0], "GLOB") == 0) {
            const ramfs_file_t *files[RAMFS_MAX_ENTRIES];
            size_t nf = ramfs_list_dir(g_cmake.src_dir, files, RAMFS_MAX_ENTRIES);
            char joined[CMAKE_VAR_VAL];
            joined[0] = '\0';
            for (size_t k = 0; k < nf; k++) {
                if (!files[k]->is_dir && glob_match(argv[2], files[k]->name)) {
                    if (joined[0]) bs_strcat(joined, " ", sizeof(joined));
                    bs_strcat(joined, files[k]->name, sizeof(joined));
                }
            }
            cmake_set_var(argv[1], joined);
            continue;
        }
        if (bs_strcasecmp(cmd, "message") == 0) {
            int start = 0;
            if (argc >= 1 && (bs_strcmp(argv[0], "STATUS") == 0 ||
                              bs_strcmp(argv[0], "WARNING") == 0 ||
                              bs_strcmp(argv[0], "FATAL_ERROR") == 0)) {
                if (bs_strcmp(argv[0], "FATAL_ERROR") == 0) g_cmake.fatal = 1;
                start = 1;
            }
            bs_print(ctx, "-- ");
            for (int k = start; k < argc; k++) {
                if (k > start) bs_print(ctx, " ");
                bs_print(ctx, argv[k]);
            }
            bs_print(ctx, "\n");
            continue;
        }
        if (bs_strcasecmp(cmd, "add_executable") == 0 || bs_strcasecmp(cmd, "add_library") == 0) {
            if (argc >= 2 && g_cmake.ntargets < CMAKE_MAX_TARGETS) {
                cmake_target_t *t = &g_cmake.targets[g_cmake.ntargets++];
                bs_strcpy(t->name, argv[0], sizeof(t->name));
                t->is_lib = (bs_strcasecmp(cmd, "add_library") == 0);
                t->is_cxx = 0;
                t->nsrcs = 0;
                t->nlibs = 0;
                for (int k = 1; k < argc; k++) {
                    if (t->is_lib && k == 1 &&
                        (bs_strcasecmp(argv[k], "STATIC") == 0 ||
                         bs_strcasecmp(argv[k], "SHARED") == 0 ||
                         bs_strcasecmp(argv[k], "OBJECT") == 0))
                        continue;
                    if (t->nsrcs < CMAKE_MAX_SRCS) {
                        if (bs_is_cxx_file(argv[k])) t->is_cxx = 1;
                        bs_join_path(g_cmake.src_dir, argv[k], t->srcs[t->nsrcs++], RAMFS_MAX_PATH_LEN);
                    }
                }
            }
            continue;
        }
        if (bs_strcasecmp(cmd, "target_link_libraries") == 0 && argc >= 2) {
            cmake_target_t *t = cmake_find_target(argv[0]);
            if (t) {
                for (int k = 1; k < argc; k++) {
                    if (bs_strcasecmp(argv[k], "PRIVATE") == 0 ||
                        bs_strcasecmp(argv[k], "PUBLIC") == 0 ||
                        bs_strcasecmp(argv[k], "INTERFACE") == 0)
                        continue;
                    if (t->nlibs < CMAKE_MAX_LIBS)
                        bs_strcpy(t->libs[t->nlibs++], argv[k], 32);
                }
            }
            continue;
        }
    }
    return g_cmake.fatal ? 1 : 0;
}

static void cmake_append(size_t *pos, const char *s) {
    while (*s && *pos + 1 < sizeof(g_cmake_out))
        g_cmake_out[(*pos)++] = *s++;
}

static int cmake_generate_ninja(const buildsys_ctx_t *ctx) {
    size_t pos = 0;
    cmake_append(&pos, "# Generated by proshivkaOS cmake\n");
    cmake_append(&pos, "rule cc\n  command = cc $in -o $out\n  description = CC $out\n\n");
    cmake_append(&pos, "rule cxx\n  command = c++ $in -o $out\n  description = CXX $out\n\n");
    cmake_append(&pos, "rule unity\n  command = unity $out $in\n  description = BUNDLE $out\n\n");

    char first_default[64];
    first_default[0] = '\0';

    for (int i = 0; i < g_cmake.ntargets; i++) {
        cmake_target_t *t = &g_cmake.targets[i];
        if (t->is_lib) continue;

        /* Собираем все исходники цели + прилинкованных библиотек */
        char all_srcs[CMAKE_MAX_SRCS * 2][RAMFS_MAX_PATH_LEN];
        int nall = 0;
        int is_cxx = t->is_cxx;

        for (int l = 0; l < t->nlibs; l++) {
            cmake_target_t *lib = cmake_find_target(t->libs[l]);
            if (lib) {
                if (lib->is_cxx) is_cxx = 1;
                for (int s = 0; s < lib->nsrcs && nall < CMAKE_MAX_SRCS * 2; s++)
                    bs_strcpy(all_srcs[nall++], lib->srcs[s], RAMFS_MAX_PATH_LEN);
            }
        }
        for (int s = 0; s < t->nsrcs && nall < CMAKE_MAX_SRCS * 2; s++)
            bs_strcpy(all_srcs[nall++], t->srcs[s], RAMFS_MAX_PATH_LEN);

        if (nall == 0) continue;

        char out_name[64];
        bs_strcpy(out_name, t->name, sizeof(out_name));
        if (!bs_ends_with(out_name, ".pbin"))
            bs_strcat(out_name, ".pbin", sizeof(out_name));

        if (!first_default[0]) bs_strcpy(first_default, out_name, sizeof(first_default));

        if (nall == 1) {
            cmake_append(&pos, "build ");
            cmake_append(&pos, out_name);
            cmake_append(&pos, is_cxx ? ": cxx " : ": cc ");
            cmake_append(&pos, all_srcs[0]);
            cmake_append(&pos, "\n");
        } else {
            char unity_name[64];
            bs_strcpy(unity_name, t->name, sizeof(unity_name));
            bs_strcat(unity_name, is_cxx ? "_unity.cpp" : "_unity.c", sizeof(unity_name));

            cmake_append(&pos, "build ");
            cmake_append(&pos, unity_name);
            cmake_append(&pos, ": unity");
            for (int s = 0; s < nall; s++) {
                cmake_append(&pos, " ");
                cmake_append(&pos, all_srcs[s]);
            }
            cmake_append(&pos, "\nbuild ");
            cmake_append(&pos, out_name);
            cmake_append(&pos, is_cxx ? ": cxx " : ": cc ");
            cmake_append(&pos, unity_name);
            cmake_append(&pos, "\n");
        }
    }

    if (first_default[0]) {
        cmake_append(&pos, "\ndefault ");
        cmake_append(&pos, first_default);
        cmake_append(&pos, "\n");
    }

    bs_mkdir_p(g_cmake.bin_dir);
    char out_path[RAMFS_MAX_PATH_LEN];
    bs_join_path(g_cmake.bin_dir, "build.ninja", out_path, sizeof(out_path));
    ramfs_touch(out_path);
    if (ramfs_write(out_path, g_cmake_out, pos) != 0) {
        bs_print(ctx, "cmake: ошибка записи build.ninja\n");
        return 1;
    }

    bs_print(ctx, "-- Сгенерировано: ");
    bs_print(ctx, out_path);
    bs_print(ctx, "\n");
    return 0;
}

int cmake_main(const buildsys_ctx_t *ctx, int argc, char **argv) {
    const char *cwd = (ctx && ctx->cwd && ctx->cwd[0]) ? ctx->cwd : "/";

    if (argc >= 2 && bs_strcmp(argv[1], "--build") == 0) {
        if (argc < 3) {
            bs_print(ctx, "использование: cmake --build <dir> [--target <name>]\n");
            return 2;
        }
        char *nargv[8];
        int nargc = 0;
        nargv[nargc++] = "ninja";
        nargv[nargc++] = "-C";
        nargv[nargc++] = argv[2];
        for (int i = 3; i < argc; i++) {
            if (bs_strcmp(argv[i], "--target") == 0 && i + 1 < argc && nargc < 7)
                nargv[nargc++] = argv[++i];
        }
        return ninja_main(ctx, nargc, nargv);
    }

    uint8_t *zp = (uint8_t *)&g_cmake;
    for (size_t i = 0; i < sizeof(g_cmake); i++) zp[i] = 0;

    bs_strcpy(g_cmake.src_dir, cwd, sizeof(g_cmake.src_dir));
    bs_strcpy(g_cmake.bin_dir, cwd, sizeof(g_cmake.bin_dir));

    for (int i = 1; i < argc; i++) {
        if (bs_strcmp(argv[i], "-S") == 0 && i + 1 < argc) {
            bs_join_path(cwd, argv[++i], g_cmake.src_dir, sizeof(g_cmake.src_dir));
        } else if (bs_strcmp(argv[i], "-B") == 0 && i + 1 < argc) {
            bs_join_path(cwd, argv[++i], g_cmake.bin_dir, sizeof(g_cmake.bin_dir));
        } else if (bs_strncmp(argv[i], "-D", 2) == 0) {
            const char *def = argv[i] + 2;
            const char *eq = def;
            while (*eq && *eq != '=') eq++;
            if (*eq == '=') {
                char vn[CMAKE_VAR_NAME];
                size_t l = (size_t)(eq - def);
                if (l >= sizeof(vn)) l = sizeof(vn) - 1;
                for (size_t k = 0; k < l; k++) vn[k] = def[k];
                vn[l] = '\0';
                cmake_set_var(vn, eq + 1);
            }
        } else if (bs_strcmp(argv[i], "-h") == 0 || bs_strcmp(argv[i], "--help") == 0) {
            bs_print(ctx, "использование: cmake [-S src] [-B build] [-DVAR=VAL] | cmake --build <dir>\n");
            return 0;
        } else {
            bs_join_path(cwd, argv[i], g_cmake.src_dir, sizeof(g_cmake.src_dir));
        }
    }

    cmake_set_var("CMAKE_SOURCE_DIR", g_cmake.src_dir);
    cmake_set_var("CMAKE_BINARY_DIR", g_cmake.bin_dir);
    cmake_set_var("CMAKE_CURRENT_SOURCE_DIR", g_cmake.src_dir);
    cmake_set_var("CMAKE_CURRENT_BINARY_DIR", g_cmake.bin_dir);

    char cm_path[RAMFS_MAX_PATH_LEN];
    bs_join_path(g_cmake.src_dir, "CMakeLists.txt", cm_path, sizeof(cm_path));
    long r = ramfs_read(cm_path, 0, g_bs_file_buf, RAMFS_MAX_FILE_SIZE);
    if (r < 0) {
        bs_print(ctx, "cmake: не найден файл: ");
        bs_print(ctx, cm_path);
        bs_print(ctx, "\n");
        return 1;
    }
    g_bs_file_buf[r] = '\0';

    if (cmake_run_script(ctx, g_bs_file_buf, (size_t)r) != 0)
        return 1;

    return cmake_generate_ninja(ctx);
}
