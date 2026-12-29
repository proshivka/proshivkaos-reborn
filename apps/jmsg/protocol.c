#include "protocol.h"

static size_t s_len(const char *s) {
    size_t n = 0;
    if (s) while (s[n]) ++n;
    return n;
}

static int s_append(char *out, size_t cap, size_t *at, const char *s) {
    size_t n = s_len(s);
    if (*at > cap || n >= cap - *at) return -1;
    for (size_t i = 0; i < n; ++i) out[(*at)++] = s[i];
    out[*at] = '\0';
    return 0;
}

static int append_json_string(char *out, size_t cap, size_t *at,
                              const char *text) {
    long n = pos_json_escape(text, s_len(text), out + *at, cap - *at);
    if (n < 0) return -1;
    *at += (size_t)n;
    return 0;
}

static int utf8_sequence_length(const unsigned char *p, size_t remaining) {
    unsigned char c = p[0];
    if (c >= 0xC2 && c <= 0xDF && remaining >= 2 &&
        (p[1] & 0xC0) == 0x80) return 2;
    if (c >= 0xE0 && c <= 0xEF && remaining >= 3 &&
        (p[1] & 0xC0) == 0x80 &&
        (p[2] & 0xC0) == 0x80) {
        if (c == 0xE0 && p[1] < 0xA0) return 0;
        if (c == 0xED && p[1] >= 0xA0) return 0;
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4 && remaining >= 4 &&
        (p[1] & 0xC0) == 0x80 &&
        (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        if (c == 0xF0 && p[1] < 0x90) return 0;
        if (c == 0xF4 && p[1] >= 0x90) return 0;
        return 4;
    }
    return 0;
}

int jmsg_validate_nick(const char *nick) {
    size_t n = s_len(nick);
    if (!n || n > JMSG_MAX_NICK_BYTES) return -1;
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)nick[i];
        if (c < 0x80) {
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-')) return -1;
            ++i;
        } else {
            /* The server performs the authoritative Unicode category check.
             * Here we reject malformed UTF-8 and leave Unicode letter/digit
             * classification to java.lang.Character on the server. */
            int k = utf8_sequence_length((const unsigned char *)nick + i, n - i);
            if (!k || i + (size_t)k > n) return -1;
            i += (size_t)k;
        }
    }
    return 0;
}

int jmsg_validate_text(const char *text, size_t max_bytes) {
    size_t n = s_len(text);
    if (!n || n > max_bytes) return -1;
    for (size_t i = 0; i < n; ++i)
        if (text[i] == '\r' || text[i] == '\n') return -1;
    return 0;
}

int jmsg_json_parse(jmsg_json_t *json, const char *wire, size_t length) {
    if (!json || !wire) return -1;
    return pos_json_parse(&json->doc, wire, length, json->tokens,
                          JMSG_JSON_TOKENS);
}

int jmsg_json_get_string(const jmsg_json_t *json, const char *key,
                         char *out, size_t capacity) {
    if (!json || !key || !out || !capacity) return -1;
    out[0] = '\0';
    size_t token = pos_json_object_get(&json->doc, json->doc.root, key);
    if (token == POS_JSON_NO_TOKEN) return -1;
    long n = pos_json_string(&json->doc, token, out, capacity);
    if (n < 0 || (size_t)n >= capacity) { out[0] = '\0'; return -1; }
    return 0;
}

int jmsg_encode_join(const char *nick, char *out, size_t capacity,
                     size_t *written) {
    if (!nick || !out || !capacity || !written) return -1;
    size_t at = 0;
    out[0] = '\0';
    if (s_append(out, capacity, &at, "{\"type\":\"join\",\"nick\":") < 0 ||
        append_json_string(out, capacity, &at, nick) < 0 ||
        s_append(out, capacity, &at, "}") < 0) return -1;
    *written = at;
    return 0;
}

int jmsg_encode_message(const char *text, char *out, size_t capacity,
                        size_t *written) {
    if (!text || !out || !capacity || !written) return -1;
    size_t at = 0;
    out[0] = '\0';
    if (s_append(out, capacity, &at, "{\"type\":\"message\",\"text\":") < 0 ||
        append_json_string(out, capacity, &at, text) < 0 ||
        s_append(out, capacity, &at, "}") < 0) return -1;
    *written = at;
    return 0;
}
