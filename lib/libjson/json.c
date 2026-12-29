#include <proshivkaos/json.h>

#include <limits.h>
#include <string.h>

#define PARSE_ERR_SYNTAX   POS_JSON_ERR_SYNTAX
#define PARSE_ERR_TOKENS   POS_JSON_ERR_TOKENS
#define PARSE_ERR_DEPTH    POS_JSON_ERR_DEPTH
#define PARSE_ERR_ARGUMENT POS_JSON_ERR_ARGUMENT

struct parser {
    pos_json_doc_t *doc;
    size_t pos;
};

static void skip_ws(struct parser *p) {
    while (p->pos < p->doc->source_len) {
        char c = p->doc->source[p->pos];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') break;
        ++p->pos;
    }
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_hex4(const char *s, uint32_t *value) {
    uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i) {
        int h = hex_value(s[i]);
        if (h < 0) return -1;
        v = (v << 4) | (uint32_t)h;
    }
    *value = v;
    return 0;
}

static int scan_string(struct parser *p, size_t *content_start, size_t *content_len) {
    const char *s = p->doc->source;
    size_t n = p->doc->source_len;
    if (p->pos >= n || s[p->pos] != '"') return PARSE_ERR_SYNTAX;
    ++p->pos;
    *content_start = p->pos;
    while (p->pos < n) {
        unsigned char c = (unsigned char)s[p->pos++];
        if (c == '"') {
            *content_len = (p->pos - 1) - *content_start;
            return 0;
        }
        if (c < 0x20) return PARSE_ERR_SYNTAX;
        if (c != '\\') continue;
        if (p->pos >= n) return PARSE_ERR_SYNTAX;
        char e = s[p->pos++];
        if (e == '"' || e == '\\' || e == '/' || e == 'b' ||
            e == 'f' || e == 'n' || e == 'r' || e == 't') continue;
        if (e != 'u' || n - p->pos < 4) return PARSE_ERR_SYNTAX;
        uint32_t cp;
        if (parse_hex4(s + p->pos, &cp) != 0) return PARSE_ERR_SYNTAX;
        p->pos += 4;
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (n - p->pos < 6 || s[p->pos] != '\\' || s[p->pos + 1] != 'u')
                return PARSE_ERR_SYNTAX;
            uint32_t low;
            if (parse_hex4(s + p->pos + 2, &low) != 0 || low < 0xDC00 || low > 0xDFFF)
                return PARSE_ERR_SYNTAX;
            p->pos += 6;
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            return PARSE_ERR_SYNTAX;
        }
    }
    return PARSE_ERR_SYNTAX;
}

static size_t add_token(pos_json_doc_t *d, pos_json_type_t type,
                        size_t start, size_t key_start, size_t key_len) {
    if (d->token_count >= d->token_capacity) return POS_JSON_NO_TOKEN;
    size_t id = d->token_count++;
    pos_json_token_t *t = &d->tokens[id];
    t->type = type;
    t->start = start;
    t->end = start;
    t->key_start = key_start;
    t->key_len = key_len;
    t->first_child = POS_JSON_NO_TOKEN;
    t->next_sibling = POS_JSON_NO_TOKEN;
    return id;
}

static void append_child(pos_json_doc_t *d, size_t parent, size_t child) {
    pos_json_token_t *p = &d->tokens[parent];
    if (p->first_child == POS_JSON_NO_TOKEN) {
        p->first_child = child;
        return;
    }
    size_t cur = p->first_child;
    while (d->tokens[cur].next_sibling != POS_JSON_NO_TOKEN)
        cur = d->tokens[cur].next_sibling;
    d->tokens[cur].next_sibling = child;
}

static int parse_value(struct parser *p, size_t parent,
                       size_t key_start, size_t key_len, unsigned depth,
                       size_t *result);

static int parse_object(struct parser *p, size_t id, unsigned depth) {
    pos_json_doc_t *d = p->doc;
    const char *s = d->source;
    ++p->pos; /* { */
    skip_ws(p);
    if (p->pos < d->source_len && s[p->pos] == '}') {
        ++p->pos;
        d->tokens[id].end = p->pos;
        return 0;
    }
    for (;;) {
        size_t ks, kl;
        int rc = scan_string(p, &ks, &kl);
        if (rc < 0) return rc;
        skip_ws(p);
        if (p->pos >= d->source_len || s[p->pos++] != ':') return PARSE_ERR_SYNTAX;
        skip_ws(p);
        size_t child;
        rc = parse_value(p, id, ks, kl, depth + 1, &child);
        if (rc < 0) return rc;
        append_child(d, id, child);
        skip_ws(p);
        if (p->pos >= d->source_len) return PARSE_ERR_SYNTAX;
        char c = s[p->pos++];
        if (c == '}') break;
        if (c != ',') return PARSE_ERR_SYNTAX;
        skip_ws(p);
    }
    d->tokens[id].end = p->pos;
    return 0;
}

static int parse_array(struct parser *p, size_t id, unsigned depth) {
    pos_json_doc_t *d = p->doc;
    const char *s = d->source;
    ++p->pos; /* [ */
    skip_ws(p);
    if (p->pos < d->source_len && s[p->pos] == ']') {
        ++p->pos;
        d->tokens[id].end = p->pos;
        return 0;
    }
    for (;;) {
        size_t child;
        int rc = parse_value(p, id, POS_JSON_NO_TOKEN, 0, depth + 1, &child);
        if (rc < 0) return rc;
        append_child(d, id, child);
        skip_ws(p);
        if (p->pos >= d->source_len) return PARSE_ERR_SYNTAX;
        char c = s[p->pos++];
        if (c == ']') break;
        if (c != ',') return PARSE_ERR_SYNTAX;
        skip_ws(p);
    }
    d->tokens[id].end = p->pos;
    return 0;
}

static int parse_number(struct parser *p, size_t id) {
    const char *s = p->doc->source;
    size_t n = p->doc->source_len;
    size_t i = p->pos;
    if (i < n && s[i] == '-') ++i;
    if (i >= n) return PARSE_ERR_SYNTAX;
    if (s[i] == '0') {
        ++i;
        if (i < n && s[i] >= '0' && s[i] <= '9') return PARSE_ERR_SYNTAX;
    } else {
        if (s[i] < '1' || s[i] > '9') return PARSE_ERR_SYNTAX;
        while (i < n && s[i] >= '0' && s[i] <= '9') ++i;
    }
    if (i < n && s[i] == '.') {
        ++i;
        if (i >= n || s[i] < '0' || s[i] > '9') return PARSE_ERR_SYNTAX;
        while (i < n && s[i] >= '0' && s[i] <= '9') ++i;
    }
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < n && (s[i] == '+' || s[i] == '-')) ++i;
        if (i >= n || s[i] < '0' || s[i] > '9') return PARSE_ERR_SYNTAX;
        while (i < n && s[i] >= '0' && s[i] <= '9') ++i;
    }
    p->doc->tokens[id].end = i;
    p->pos = i;
    return 0;
}

static int parse_value(struct parser *p, size_t parent,
                       size_t key_start, size_t key_len, unsigned depth,
                       size_t *result) {
    (void)parent;
    pos_json_doc_t *d = p->doc;
    const char *s = d->source;
    if (depth > POS_JSON_MAX_DEPTH) return PARSE_ERR_DEPTH;
    skip_ws(p);
    if (p->pos >= d->source_len) return PARSE_ERR_SYNTAX;
    size_t start = p->pos;
    char c = s[p->pos];
    pos_json_type_t type;
    if (c == '{') type = POS_JSON_OBJECT;
    else if (c == '[') type = POS_JSON_ARRAY;
    else if (c == '"') type = POS_JSON_STRING;
    else if (c == '-' || (c >= '0' && c <= '9')) type = POS_JSON_NUMBER;
    else if (c == 't') type = POS_JSON_TRUE;
    else if (c == 'f') type = POS_JSON_FALSE;
    else if (c == 'n') type = POS_JSON_NULL;
    else return PARSE_ERR_SYNTAX;

    size_t id = add_token(d, type, start, key_start, key_len);
    if (id == POS_JSON_NO_TOKEN) return PARSE_ERR_TOKENS;
    *result = id;

    int rc = 0;
    if (type == POS_JSON_OBJECT) rc = parse_object(p, id, depth);
    else if (type == POS_JSON_ARRAY) rc = parse_array(p, id, depth);
    else if (type == POS_JSON_STRING) {
        size_t ss, sl;
        rc = scan_string(p, &ss, &sl);
        if (rc == 0) {
            d->tokens[id].start = ss;
            d->tokens[id].end = ss + sl;
        }
    } else if (type == POS_JSON_NUMBER) rc = parse_number(p, id);
    else {
        const char *word = type == POS_JSON_TRUE ? "true" :
                           type == POS_JSON_FALSE ? "false" : "null";
        size_t len = type == POS_JSON_NULL ? 4 : (type == POS_JSON_TRUE ? 4 : 5);
        if (d->source_len - p->pos < len || memcmp(s + p->pos, word, len) != 0)
            rc = PARSE_ERR_SYNTAX;
        else {
            p->pos += len;
            d->tokens[id].end = p->pos;
        }
    }
    return rc;
}

int pos_json_parse(pos_json_doc_t *doc, const char *source, size_t source_len,
                    pos_json_token_t *tokens, size_t token_capacity) {
    if (!doc || !source || !tokens || token_capacity == 0) return PARSE_ERR_ARGUMENT;
    doc->source = source;
    doc->source_len = source_len;
    doc->tokens = tokens;
    doc->token_capacity = token_capacity;
    doc->token_count = 0;
    doc->root = POS_JSON_NO_TOKEN;
    doc->error_offset = 0;
    struct parser p = { doc, 0 };
    size_t root;
    int rc = parse_value(&p, POS_JSON_NO_TOKEN, POS_JSON_NO_TOKEN, 0, 0, &root);
    if (rc == 0) {
        skip_ws(&p);
        if (p.pos != source_len) rc = PARSE_ERR_SYNTAX;
    }
    if (rc < 0) {
        doc->error_offset = p.pos;
        doc->root = POS_JSON_NO_TOKEN;
        return rc;
    }
    doc->root = root;
    return 0;
}

static int decoded_string_equals(const char *s, size_t n, const char *text) {
    size_t i = 0, out = 0, text_len;
    if (!text) return 0;
    text_len = strlen(text);
    while (i < n) {
        uint32_t cp;
        unsigned char c = (unsigned char)s[i++];
        unsigned char bytes[4];
        size_t count;
        if (c != '\\') {
            bytes[0] = c;
            count = 1;
        } else {
            if (i >= n) return 0;
            char e = s[i++];
            switch (e) {
                case '"': cp = '"'; break;
                case '\\': cp = '\\'; break;
                case '/': cp = '/'; break;
                case 'b': cp = '\b'; break;
                case 'f': cp = '\f'; break;
                case 'n': cp = '\n'; break;
                case 'r': cp = '\r'; break;
                case 't': cp = '\t'; break;
                case 'u': {
                    if (n - i < 4 || parse_hex4(s + i, &cp) != 0) return 0;
                    i += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        uint32_t low;
                        if (n - i < 6 || s[i] != '\\' || s[i + 1] != 'u' ||
                            parse_hex4(s + i + 2, &low) != 0 ||
                            low < 0xDC00 || low > 0xDFFF) return 0;
                        i += 6;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return 0;
                    }
                    break;
                }
                default: return 0;
            }
            if (cp <= 0x7F) { bytes[0] = (unsigned char)cp; count = 1; }
            else if (cp <= 0x7FF) {
                bytes[0] = (unsigned char)(0xC0u | (cp >> 6));
                bytes[1] = (unsigned char)(0x80u | (cp & 0x3Fu));
                count = 2;
            } else if (cp <= 0xFFFF) {
                bytes[0] = (unsigned char)(0xE0u | (cp >> 12));
                bytes[1] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
                bytes[2] = (unsigned char)(0x80u | (cp & 0x3Fu));
                count = 3;
            } else {
                bytes[0] = (unsigned char)(0xF0u | (cp >> 18));
                bytes[1] = (unsigned char)(0x80u | ((cp >> 12) & 0x3Fu));
                bytes[2] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
                bytes[3] = (unsigned char)(0x80u | (cp & 0x3Fu));
                count = 4;
            }
        }
        if (out > text_len || count > text_len - out ||
            memcmp(text + out, bytes, count) != 0) return 0;
        out += count;
    }
    return out == text_len;
}

static int decode_string_span(const char *s, size_t n, char *out,
                              size_t cap, size_t *written) {
    size_t i = 0, o = 0;
    while (i < n) {
        uint32_t cp;
        unsigned char c = (unsigned char)s[i++];
        if (c != '\\') {
            if (out && cap) {
                if (o + 1 >= cap) { out[o < cap ? o : cap - 1] = '\0'; return POS_JSON_ERR_OUTPUT; }
                out[o] = (char)c;
            }
            ++o;
            continue;
        } else {
            if (i >= n) return -1;
            char e = s[i++];
            switch (e) {
                case '"': cp = '"'; break;
                case '\\': cp = '\\'; break;
                case '/': cp = '/'; break;
                case 'b': cp = '\b'; break;
                case 'f': cp = '\f'; break;
                case 'n': cp = '\n'; break;
                case 'r': cp = '\r'; break;
                case 't': cp = '\t'; break;
                case 'u': {
                    if (n - i < 4 || parse_hex4(s + i, &cp) != 0) return -1;
                    i += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        uint32_t low;
                        if (n - i < 6 || s[i] != '\\' || s[i + 1] != 'u' ||
                            parse_hex4(s + i + 2, &low) != 0 || low < 0xDC00 || low > 0xDFFF)
                            return -1;
                        i += 6;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    }
                    break;
                }
                default: return -1;
            }
        }
        unsigned char bytes[4];
        size_t count;
        if (cp <= 0x7F) { bytes[0] = (unsigned char)cp; count = 1; }
        else if (cp <= 0x7FF) {
            bytes[0] = (unsigned char)(0xC0 | (cp >> 6));
            bytes[1] = (unsigned char)(0x80 | (cp & 0x3F)); count = 2;
        } else if (cp <= 0xFFFF) {
            bytes[0] = (unsigned char)(0xE0 | (cp >> 12));
            bytes[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
            bytes[2] = (unsigned char)(0x80 | (cp & 0x3F)); count = 3;
        } else {
            bytes[0] = (unsigned char)(0xF0 | (cp >> 18));
            bytes[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
            bytes[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
            bytes[3] = (unsigned char)(0x80 | (cp & 0x3F)); count = 4;
        }
        if (out && cap && o + count < cap) memcpy(out + o, bytes, count);
        else if (out && cap) { out[o < cap ? o : cap - 1] = '\0'; return POS_JSON_ERR_OUTPUT; }
        o += count;
    }
    if (out && cap) out[o] = '\0';
    *written = o;
    return 0;
}

size_t pos_json_object_get(const pos_json_doc_t *doc, size_t object,
                            const char *key) {
    if (!doc || !key || object >= doc->token_count ||
        doc->tokens[object].type != POS_JSON_OBJECT) return POS_JSON_NO_TOKEN;
    for (size_t id = doc->tokens[object].first_child;
         id != POS_JSON_NO_TOKEN; id = doc->tokens[id].next_sibling) {
        const pos_json_token_t *t = &doc->tokens[id];
        if (t->key_start == POS_JSON_NO_TOKEN) continue;
        if (decoded_string_equals(doc->source + t->key_start, t->key_len, key))
            return id;
    }
    return POS_JSON_NO_TOKEN;
}

size_t pos_json_array_get(const pos_json_doc_t *doc, size_t array,
                           size_t index) {
    if (!doc || array >= doc->token_count || doc->tokens[array].type != POS_JSON_ARRAY)
        return POS_JSON_NO_TOKEN;
    size_t id = doc->tokens[array].first_child;
    while (id != POS_JSON_NO_TOKEN && index--) id = doc->tokens[id].next_sibling;
    return id;
}

long pos_json_string(const pos_json_doc_t *doc, size_t token,
                      char *out, size_t out_capacity) {
    if (!doc || token >= doc->token_count || doc->tokens[token].type != POS_JSON_STRING)
        return -1;
    size_t written = 0;
    int rc = decode_string_span(doc->source + doc->tokens[token].start,
                                doc->tokens[token].end - doc->tokens[token].start,
                                out, out_capacity, &written);
    return rc < 0 ? (rc == -2 ? POS_JSON_ERR_OUTPUT : rc) : (long)written;
}

int pos_json_string_equals(const pos_json_doc_t *doc, size_t token,
                            const char *text) {
    if (!doc || !text || token >= doc->token_count ||
        doc->tokens[token].type != POS_JSON_STRING) return 0;
    return decoded_string_equals(doc->source + doc->tokens[token].start,
                                 doc->tokens[token].end - doc->tokens[token].start,
                                 text);
}

int pos_json_integer(const pos_json_doc_t *doc, size_t token, int64_t *out) {
    if (!doc || !out || token >= doc->token_count || doc->tokens[token].type != POS_JSON_NUMBER)
        return -1;
    const char *s = doc->source + doc->tokens[token].start;
    size_t n = doc->tokens[token].end - doc->tokens[token].start;
    size_t i = 0;
    int negative = 0;
    if (i < n && s[i] == '-') { negative = 1; ++i; }
    if (i == n) return -1;
    uint64_t value = 0;
    for (; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9') return -1; /* integer only */
        unsigned digit = (unsigned)(s[i] - '0');
        uint64_t limit = negative ? (uint64_t)INT64_MAX + 1u : (uint64_t)INT64_MAX;
        if (value > (limit - digit) / 10u) return -1;
        value = value * 10u + digit;
    }
    if (negative) *out = value == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)value;
    else *out = (int64_t)value;
    return 0;
}

int pos_json_boolean(const pos_json_doc_t *doc, size_t token, int *out) {
    if (!doc || !out || token >= doc->token_count) return -1;
    if (doc->tokens[token].type == POS_JSON_TRUE) { *out = 1; return 0; }
    if (doc->tokens[token].type == POS_JSON_FALSE) { *out = 0; return 0; }
    return -1;
}

long pos_json_escape(const char *text, size_t text_len,
                      char *out, size_t out_capacity) {
    if (!text || !out) return -1;
    size_t o = 0;
#define PUT_BYTE(b) do { if (o >= out_capacity) return -2; out[o++] = (char)(b); } while (0)
    PUT_BYTE('"');
    for (size_t i = 0; i < text_len; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c == '"' || c == '\\') {
            PUT_BYTE('\\'); PUT_BYTE(c);
        } else if (c == '\b') { PUT_BYTE('\\'); PUT_BYTE('b'); }
        else if (c == '\f') { PUT_BYTE('\\'); PUT_BYTE('f'); }
        else if (c == '\n') { PUT_BYTE('\\'); PUT_BYTE('n'); }
        else if (c == '\r') { PUT_BYTE('\\'); PUT_BYTE('r'); }
        else if (c == '\t') { PUT_BYTE('\\'); PUT_BYTE('t'); }
        else if (c < 0x20) {
            static const char hex[] = "0123456789abcdef";
            PUT_BYTE('\\'); PUT_BYTE('u'); PUT_BYTE('0'); PUT_BYTE('0');
            PUT_BYTE(hex[c >> 4]); PUT_BYTE(hex[c & 15]);
        } else PUT_BYTE(c);
    }
    PUT_BYTE('"');
    if (o >= out_capacity) return POS_JSON_ERR_OUTPUT;
    out[o] = '\0';
#undef PUT_BYTE
    return (long)o;
}
