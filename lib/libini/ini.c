#include <proshivkaos/ini.h>

#include <string.h>

#define INI_ERR_ARGUMENT POS_INI_ERR_ARGUMENT
#define INI_ERR_SYNTAX   POS_INI_ERR_SYNTAX
#define INI_ERR_FULL     POS_INI_ERR_FULL

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') ++s;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r'))
        s[--n] = '\0';
    return s;
}

static int name_valid(const char *s) {
    size_t n = strlen(s);
    if (!n || n >= POS_INI_MAX_NAME) return 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x21 || c == '[' || c == ']' || c == '=' || c == ';' || c == '#')
            return 0;
    }
    return 1;
}

static int same(const char *a, const char *b) {
    return a && b && strcmp(a, b) == 0;
}

static char *strip_inline_comment(char *value) {
    int quoted = 0, escaped = 0;
    for (char *p = value; *p; ++p) {
        if (escaped) { escaped = 0; continue; }
        if (quoted && *p == '\\') { escaped = 1; continue; }
        if (*p == '"') { quoted = !quoted; continue; }
        if (!quoted && (*p == ';' || *p == '#') &&
            (p == value || p[-1] == ' ' || p[-1] == '\t')) {
            *p = '\0';
            break;
        }
    }
    return value;
}

static int decode_quoted(char *value) {
    size_t n = strlen(value);
    if (n < 2 || value[0] != '"') return 0;
    if (value[n - 1] != '"') return -1;
    size_t r = 1, w = 0;
    while (r < n - 1) {
        char c = value[r++];
        if (c == '\\') {
            if (r >= n - 1) return -1;
            char e = value[r++];
            switch (e) {
                case '\\': c = '\\'; break;
                case '"': c = '"'; break;
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                default: return -1;
            }
        }
        value[w++] = c;
    }
    value[w] = '\0';
    return 0;
}

int pos_ini_parse(pos_ini_t *ini, char *text) {
    if (!ini || !text) return INI_ERR_ARGUMENT;
    ini->count = 0;
    ini->error_line = 0;
    char *section = (char *)"";
    char *line = text;
    size_t line_no = 0;

    while (*line) {
        ++line_no;
        char *next = strchr(line, '\n');
        if (next) *next++ = '\0';
        char *p = trim(line);
        if (*p && *p != ';' && *p != '#') {
            if (*p == '[') {
                char *close = strchr(p + 1, ']');
                if (!close) { ini->error_line = line_no; return INI_ERR_SYNTAX; }
                *close = '\0';
                char *name = trim(p + 1);
                char *tail = trim(close + 1);
                if (*tail == ';' || *tail == '#') *tail = '\0';
                if (*tail || !name_valid(name)) {
                    ini->error_line = line_no;
                    return INI_ERR_SYNTAX;
                }
                section = name;
            } else {
                char *eq = strchr(p, '=');
                if (!eq) { ini->error_line = line_no; return INI_ERR_SYNTAX; }
                *eq = '\0';
                char *key = trim(p);
                char *value = trim(eq + 1);
                if (!name_valid(key)) { ini->error_line = line_no; return INI_ERR_SYNTAX; }
                strip_inline_comment(value);
                value = trim(value);
                if (*value == '"') {
                    if (decode_quoted(value) != 0) {
                        ini->error_line = line_no;
                        return INI_ERR_SYNTAX;
                    }
                }
                size_t i;
                for (i = 0; i < ini->count; ++i) {
                    if (same(ini->entries[i].section, section) && same(ini->entries[i].key, key)) {
                        ini->entries[i].value = value;
                        break;
                    }
                }
                if (i == ini->count) {
                    if (ini->count >= POS_INI_MAX_ENTRIES) {
                        ini->error_line = line_no;
                        return INI_ERR_FULL;
                    }
                    ini->entries[ini->count].section = section;
                    ini->entries[ini->count].key = key;
                    ini->entries[ini->count].value = value;
                    ++ini->count;
                }
            }
        }
        if (!next) break;
        line = next;
    }
    return 0;
}

const char *pos_ini_get(const pos_ini_t *ini, const char *section,
                         const char *key) {
    if (!ini || !section || !key) return 0;
    for (size_t i = 0; i < ini->count; ++i) {
        if (same(ini->entries[i].section, section) && same(ini->entries[i].key, key))
            return ini->entries[i].value;
    }
    return 0;
}

int pos_ini_get_int(const pos_ini_t *ini, const char *section,
                     const char *key, int64_t *out) {
    const char *s = pos_ini_get(ini, section, key);
    if (!s || !out || !*s) return -1;
    int negative = 0;
    if (*s == '-') { negative = 1; ++s; }
    if (!*s) return -1;
    uint64_t value = 0;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9') return -1;
        unsigned d = (unsigned)(*s - '0');
        uint64_t limit = negative ? (uint64_t)INT64_MAX + 1u : (uint64_t)INT64_MAX;
        if (value > (limit - d) / 10u) return -1;
        value = value * 10u + d;
    }
    if (negative) *out = value == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)value;
    else *out = (int64_t)value;
    return 0;
}

int pos_ini_get_bool(const pos_ini_t *ini, const char *section,
                      const char *key, int *out) {
    const char *s = pos_ini_get(ini, section, key);
    if (!s || !out) return -1;
    if (strcmp(s, "true") == 0 || strcmp(s, "yes") == 0 || strcmp(s, "1") == 0 || strcmp(s, "on") == 0) {
        *out = 1; return 0;
    }
    if (strcmp(s, "false") == 0 || strcmp(s, "no") == 0 || strcmp(s, "0") == 0 || strcmp(s, "off") == 0) {
        *out = 0; return 0;
    }
    return -1;
}
