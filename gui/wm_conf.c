/* gui/wm_conf.c — разбор /etc/wm.conf. См. wm_conf.h и docs/WM_TILING.md. */
#include "wm_conf.h"

/* Значения по умолчанию задаются тем же текстом, что configs/wm.conf, —
 * так встроенный конфиг и файл не расходятся. Mod = Alt: Ctrl-комбинации
 * keyboard.c превращает в управляющие коды (Ctrl+H == Backspace), а
 * Alt+Shift там переключает раскладку RU/EN, поэтому Shift в бинды
 * по умолчанию не входит. */
static const char default_text[] =
    "set $mod Alt\n"
    "gaps 2\n"
    "border 1\n"
    "default_split h\n"
    "autostart terminal\n"
    "bind $mod+Return exec terminal\n"
    "bind $mod+e exec files\n"
    "bind $mod+i exec image\n"
    "bind $mod+s exec settings\n"
    "bind $mod+h focus left\n"
    "bind $mod+j focus down\n"
    "bind $mod+k focus up\n"
    "bind $mod+l focus right\n"
    "bind $mod+Left move left\n"
    "bind $mod+Down move down\n"
    "bind $mod+Up move up\n"
    "bind $mod+Right move right\n"
    "bind $mod+b split h\n"
    "bind $mod+v split v\n"
    "bind $mod+f float\n"
    "bind $mod+g fullscreen\n"
    "bind $mod+Space menu\n"
    "bind $mod+q kill\n"
    "bind $mod+c reload\n"
    "bind $mod+= resize grow right 5\n"
    "bind $mod+- resize shrink right 5\n"
    "bind $mod+] resize grow down 5\n"
    "bind $mod+[ resize shrink down 5\n";

/* ---- маленькие строковые помощники (без libc) ------------------------ */

static int lc(int ch) { return (ch >= 'A' && ch <= 'Z') ? ch + 32 : ch; }

static int streq_ci(const char *a, const char *b) {
    while (*a && *b) { if (lc(*a) != lc(*b)) return 0; a++; b++; }
    return *a == *b;
}

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

static int scopy(char *dst, int cap, const char *src) {
    int n = slen(src);
    if (n >= cap) return -1;
    for (int i = 0; i <= n; i++) dst[i] = src[i];
    return 0;
}

static int parse_int(const char *s, int *out) {
    int sign = 1, v = 0, any = 0;
    if (*s == '-') { sign = -1; s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); any = 1; s++; if (v > 100000) return -1; }
    if (!any || *s) return -1;
    *out = sign * v;
    return 0;
}

static int tokenize(char *line, char **tok, int max) {
    int n = 0;
    char *p = line;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#') break;       /* '#' — комментарий, если с начала токена */
        if (n >= max) return -1;
        tok[n++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) { *p = 0; p++; }
    }
    return n;
}

/* ---- переменные ------------------------------------------------------ */

static int is_name_ch(int ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9') || ch == '_';
}

static int expand(const wmc_conf_t *c, const char *in, char *out, int cap) {
    int o = 0;
    while (*in) {
        if (*in == '$') {
            char name[16];
            int k = 0;
            const char *q = in + 1;
            while (is_name_ch(*q)) { if (k >= 15) return -1; name[k++] = *q++; }
            name[k] = 0;
            const char *val = 0;
            for (int i = 0; i < c->nvars; i++)
                if (streq_ci(c->vars[i].name, name)) { val = c->vars[i].value; break; }
            if (!k || !val) return -1;
            for (; *val; val++) { if (o >= cap - 1) return -1; out[o++] = *val; }
            in = q;
        } else {
            if (o >= cap - 1) return -1;
            out[o++] = *in++;
        }
    }
    out[o] = 0;
    return 0;
}

/* ---- ключи и команды ------------------------------------------------- */

static int parse_key_name(const char *s, int *key) {
    if (s[0] && !s[1]) { *key = lc((unsigned char)s[0]); return 0; }
    static const struct { const char *name; int key; } named[] = {
        { "Return", '\n' }, { "Enter", '\n' }, { "Tab", '\t' },
        { "Escape", 27 }, { "Esc", 27 }, { "Space", ' ' },
        { "Left", WMC_KEY_LEFT }, { "Right", WMC_KEY_RIGHT },
        { "Up", WMC_KEY_UP }, { "Down", WMC_KEY_DOWN },
    };
    for (unsigned i = 0; i < sizeof(named) / sizeof(named[0]); i++)
        if (streq_ci(s, named[i].name)) { *key = named[i].key; return 0; }
    return -1;
}

/* "Alt+Shift+h" -> mods + key. '+' в начале части считается клавишей ("Alt++"). */
static int parse_keyspec(const char *spec, uint8_t *mods, int *key) {
    char part[16];
    int m = 0, start = 0, len = slen(spec);
    while (start < len) {
        int end = start + 1;
        while (end < len && spec[end] != '+') end++;
        int n = end - start;
        if (n >= (int)sizeof(part)) return -1;
        for (int i = 0; i < n; i++) part[i] = spec[start + i];
        part[n] = 0;

        if (end >= len) {                  /* последняя часть — сама клавиша */
            if (parse_key_name(part, key) != 0) return -1;
            *mods = (uint8_t)m;
            return 0;
        }
        if (streq_ci(part, "Alt") || streq_ci(part, "Mod1")) m |= WMC_MOD_ALT;
        else if (streq_ci(part, "Shift")) m |= WMC_MOD_SHIFT;
        else return -1;                    /* в т.ч. Ctrl/Super — не поддерживаются */
        start = end + 1;
    }
    return -1;
}

static int parse_dir(const char *s, int *d) {
    if (streq_ci(s, "left"))  { *d = 0; return 0; }
    if (streq_ci(s, "right")) { *d = 1; return 0; }
    if (streq_ci(s, "up"))    { *d = 2; return 0; }
    if (streq_ci(s, "down"))  { *d = 3; return 0; }
    return -1;
}

static int parse_split(const char *s, int *k) {
    if (streq_ci(s, "h") || streq_ci(s, "horizontal")) { *k = 1; return 0; }
    if (streq_ci(s, "v") || streq_ci(s, "vertical"))   { *k = 2; return 0; }
    return -1;
}

/* tok[0..n): команда после ключа. */
static int parse_command(char **tok, int n, wmc_bind_t *b) {
    if (n < 1) return -1;
    const char *cmd = tok[0];
    if (streq_ci(cmd, "exec")) {
        if (n != 2 || scopy(b->str, WMC_STR, tok[1]) != 0) return -1;
        b->cmd = WMC_CMD_EXEC; return 0;
    }
    if (streq_ci(cmd, "focus")) {
        if (n != 2 || parse_dir(tok[1], &b->arg) != 0) return -1;
        b->cmd = WMC_CMD_FOCUS; return 0;
    }
    if (streq_ci(cmd, "move")) {
        if (n != 2 || parse_dir(tok[1], &b->arg) != 0) return -1;
        b->cmd = WMC_CMD_MOVE; return 0;
    }
    if (streq_ci(cmd, "split")) {
        if (n != 2 || parse_split(tok[1], &b->arg) != 0) return -1;
        b->cmd = WMC_CMD_SPLIT; return 0;
    }
    if (streq_ci(cmd, "resize")) {          /* resize grow|shrink <dir> [percent] */
        int sign;
        if (n < 3 || n > 4) return -1;
        if (streq_ci(tok[1], "grow")) sign = 1;
        else if (streq_ci(tok[1], "shrink")) sign = -1;
        else return -1;
        if (parse_dir(tok[2], &b->arg) != 0) return -1;
        b->arg2 = 5;
        if (n == 4 && (parse_int(tok[3], &b->arg2) != 0 || b->arg2 <= 0 || b->arg2 > 50)) return -1;
        b->arg2 *= sign;
        b->cmd = WMC_CMD_RESIZE; return 0;
    }
    if (streq_ci(cmd, "kill"))       { if (n != 1) return -1; b->cmd = WMC_CMD_KILL; return 0; }
    if (streq_ci(cmd, "fullscreen")) { if (n != 1) return -1; b->cmd = WMC_CMD_FULLSCREEN; return 0; }
    if (streq_ci(cmd, "reload"))     { if (n != 1) return -1; b->cmd = WMC_CMD_RELOAD; return 0; }
    if (streq_ci(cmd, "float"))      { if (n != 1) return -1; b->cmd = WMC_CMD_FLOAT; return 0; }
    if (streq_ci(cmd, "menu"))       { if (n != 1) return -1; b->cmd = WMC_CMD_MENU; return 0; }
    return -1;
}

/* ---- одна строка ----------------------------------------------------- */

static int parse_line(wmc_conf_t *c, char *line) {
    char *tok[8];
    int n = tokenize(line, tok, 8);
    if (n < 0) return -1;
    if (n == 0) return 0;

    if (streq_ci(tok[0], "set")) {
        if (n != 3 || tok[1][0] != '$' || slen(tok[1]) < 2) return -1;
        for (const char *p = tok[1] + 1; *p; p++) if (!is_name_ch(*p)) return -1;
        int idx = -1;
        for (int i = 0; i < c->nvars; i++)
            if (streq_ci(c->vars[i].name, tok[1] + 1)) { idx = i; break; }
        if (idx < 0) {
            if (c->nvars >= WMC_MAX_VARS) return -1;
            idx = c->nvars;
        }
        if (scopy(c->vars[idx].name, sizeof c->vars[idx].name, tok[1] + 1) != 0) return -1;
        if (scopy(c->vars[idx].value, sizeof c->vars[idx].value, tok[2]) != 0) return -1;
        if (idx == c->nvars) c->nvars++;
        return 0;
    }
    if (streq_ci(tok[0], "gaps") || streq_ci(tok[0], "border")) {
        int v;
        if (n != 2 || parse_int(tok[1], &v) != 0 || v < 0 || v > 64) return -1;
        if (streq_ci(tok[0], "gaps")) c->gap = v; else c->border = v;
        return 0;
    }
    if (streq_ci(tok[0], "default_split")) {
        int k;
        if (n != 2 || parse_split(tok[1], &k) != 0) return -1;
        c->default_split = k;
        return 0;
    }
    if (streq_ci(tok[0], "autostart")) {
        if (n != 2 || c->nauto >= WMC_MAX_AUTO) return -1;
        if (scopy(c->autostart[c->nauto], WMC_STR, tok[1]) != 0) return -1;
        c->nauto++;
        return 0;
    }
    if (streq_ci(tok[0], "bind")) {
        char spec[48];
        wmc_bind_t b = { 0 };
        if (n < 3 || expand(c, tok[1], spec, sizeof spec) != 0) return -1;
        if (parse_keyspec(spec, &b.mods, &b.key) != 0) return -1;
        if (parse_command(tok + 2, n - 2, &b) != 0) return -1;

        /* Повторный bind на ту же комбинацию заменяет прежний (как в i3 — ошибка,
         * у нас — "последний выигрывает", чтобы пользовательский конфиг мог
         * переопределять умолчания). */
        for (int i = 0; i < c->nbinds; i++)
            if (c->binds[i].mods == b.mods && c->binds[i].key == b.key) {
                c->binds[i] = b;
                return 0;
            }
        if (c->nbinds >= WMC_MAX_BINDS) return -1;
        c->binds[c->nbinds++] = b;
        return 0;
    }
    return -1;
}

int wmc_parse(wmc_conf_t *c, const char *text, size_t len, int *first_err_line) {
    char line[160];
    int errors = 0, lineno = 0;
    size_t i = 0;
    if (first_err_line) *first_err_line = 0;

    while (i < len) {
        size_t j = i;
        while (j < len && text[j] != '\n') j++;
        size_t n = j - i;
        if (n > 0 && text[i + n - 1] == '\r') n--;
        lineno++;

        int bad = 0;
        if (n >= sizeof line) {
            bad = 1;
        } else {
            for (size_t k = 0; k < n; k++) line[k] = text[i + k];
            line[n] = 0;
            bad = (parse_line(c, line) != 0);
        }
        if (bad) {
            errors++;
            if (first_err_line && !*first_err_line) *first_err_line = lineno;
        }
        i = j + 1;
    }
    return errors;
}

void wmc_defaults(wmc_conf_t *c) {
    c->gap = 2;
    c->border = 1;
    c->default_split = 1;
    c->nbinds = 0;
    c->nauto = 0;
    c->nvars = 0;
    wmc_parse(c, default_text, sizeof default_text - 1, 0);
}

const wmc_bind_t *wmc_match(const wmc_conf_t *c, uint8_t mods, int key) {
    int is_letter = (key >= 'A' && key <= 'Z') || (key >= 'a' && key <= 'z');
    if (key >= 'A' && key <= 'Z') key += 32;
    if (!is_letter) mods &= (uint8_t)~WMC_MOD_SHIFT;
    for (int i = 0; i < c->nbinds; i++) {
        uint8_t bm = c->binds[i].mods;
        if (!is_letter) bm &= (uint8_t)~WMC_MOD_SHIFT;
        if (bm == mods && c->binds[i].key == key) return &c->binds[i];
    }
    return 0;
}
