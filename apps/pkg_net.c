/* apps/pkg_net.c — HTTP-клиент для пакетного менеджера (профили с сетью).
 *
 * Ответ для индекса читается в буфер вызывающего (pkg_http_get), а сам
 * пакет скачивается сразу в файл RamFS потоково (pkg_http_download): размер
 * пакета не ограничен размером статического буфера в ОЗУ.
 */
#include "pkg.h"
#include "app_api.h"
#include "netcore.h"
#include "dns.h"
#include "tcp.h"

#define PKG_HTTP_HDR_MAX 2048u
#define PKG_HTTP_CHUNK   4096u

static void str_add(char *buf, size_t *len, size_t cap, const char *s) {
    while (*s && *len < cap - 1) buf[(*len)++] = *s++;
    buf[*len] = '\0';
}

static int parse_ipv4(const char *s, uint8_t out[4]) {
    int part = 0, val = 0, has = 0;
    for (size_t i = 0; s[i]; i++) {
        if (s[i] >= '0' && s[i] <= '9') {
            val = val * 10 + (s[i] - '0');
            if (val > 255) return -1;
            has = 1;
        } else if (s[i] == '.') {
            if (!has || part >= 3) return -1;
            out[part++] = (uint8_t)val;
            val = 0; has = 0;
        } else {
            return -1;
        }
    }
    if (!has || part != 3) return -1;
    out[3] = (uint8_t)val;
    return 0;
}

static int ascii_equal_ci(const uint8_t *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        uint8_t x = a[i];
        char y = b[i];
        if (x >= 'A' && x <= 'Z') x = (uint8_t)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != (uint8_t)y) return 0;
    }
    return 1;
}

static int http_open(const char *host, uint16_t port, const char *path) {
    uint8_t ip[4];
    if (parse_ipv4(host, ip) != 0) {
        if (dns_resolve(host, ip) != DNS_OK) return -1;
    }
    if (tcp_connect(ip, port) != TCP_OK) return -1;

    char req[256];
    size_t rl = 0;
    req[0] = '\0';
    str_add(req, &rl, sizeof(req), "GET ");
    str_add(req, &rl, sizeof(req), path);
    str_add(req, &rl, sizeof(req), " HTTP/1.0\r\nHost: ");
    str_add(req, &rl, sizeof(req), host);
    str_add(req, &rl, sizeof(req), "\r\nConnection: close\r\n\r\n");

    if (tcp_send(req, rl) != (int)rl) {
        tcp_close();
        return -1;
    }
    return 0;
}

/* Проверяет строку статуса и заголовок Content-Length. header_len включает
 * завершающий CRLFCRLF. Возвращает 0, если ответ 2xx и заголовки разобраны. */
static int parse_head(const uint8_t *raw, size_t header_len,
                      size_t *content_length, int *has_length) {
    *has_length = 0;
    *content_length = 0;
    if (header_len < 12) return -1;

    /* Require an HTTP 2xx response. */
    size_t sp = 0;
    while (sp < header_len && raw[sp] != ' ') sp++;
    if (sp + 3 >= header_len || raw[sp + 1] != '2' ||
        raw[sp + 2] < '0' || raw[sp + 2] > '9' ||
        raw[sp + 3] < '0' || raw[sp + 3] > '9') return -1;

    size_t pos = 0;
    while (pos + 1 < header_len &&
           !(raw[pos] == '\r' && raw[pos + 1] == '\n')) pos++;
    if (pos + 1 >= header_len) return -1;
    pos += 2;

    while (pos + 1 < header_len) {
        size_t line_start = pos;
        while (pos + 1 < header_len &&
               !(raw[pos] == '\r' && raw[pos + 1] == '\n')) pos++;
        if (pos + 1 >= header_len) return -1;
        size_t line_len = pos - line_start;
        pos += 2;
        if (line_len == 0) break;

        if (line_len >= 15 && ascii_equal_ci(raw + line_start, "Content-Length:", 15)) {
            size_t i = line_start + 15;
            size_t end = line_start + line_len;
            while (i < end && (raw[i] == ' ' || raw[i] == '\t')) i++;
            if (i == end) return -1;
            size_t value = 0;
            for (; i < end; ++i) {
                if (raw[i] < '0' || raw[i] > '9') return -1;
                size_t digit = (size_t)(raw[i] - '0');
                if (value > ((size_t)-1 - digit) / 10u) return -1;
                value = value * 10u + digit;
            }
            *content_length = value;
            *has_length = 1;
        }
    }
    return 0;
}

/* Читает ответ до конца заголовков. buf получает первые байты ответа
 * (заголовки и, возможно, начало тела). total — сколько прочитано,
 * body_off — смещение тела в buf. */
static int http_read_head(uint8_t *buf, size_t cap, size_t *total,
                          size_t *body_off, size_t *declared, int *has_len) {
    size_t nread = 0;
    while (nread < cap) {
        int n = tcp_recv(buf + nread, cap - nread, NET_POLL_LIMIT);
        if (n <= 0) return -1;
        nread += (size_t)n;
        for (size_t i = 0; i + 3 < nread; ++i) {
            if (buf[i] == '\r' && buf[i + 1] == '\n' &&
                buf[i + 2] == '\r' && buf[i + 3] == '\n') {
                size_t hlen = i + 4;
                if (parse_head(buf, hlen, declared, has_len) != 0) return -1;
                *body_off = hlen;
                *total = nread;
                return 0;
            }
        }
    }
    return -1;
}

static int pkg_http_get(const char *host, uint16_t port, const char *path,
                        uint8_t *out_buf, size_t max_len, size_t *out_len) {
    if (!host || !path || !out_buf || !out_len || max_len == 0) return -1;
    *out_len = 0;

    if (http_open(host, port, path) != 0) return -1;

    static uint8_t head[PKG_HTTP_HDR_MAX];
    size_t total = 0, body_off = 0, declared = 0;
    int has_len = 0;
    if (http_read_head(head, sizeof(head), &total, &body_off,
                       &declared, &has_len) != 0) {
        tcp_close();
        return -1;
    }
    if (has_len && declared > max_len) { tcp_close(); return -1; }

    size_t got = total - body_off;
    if (got > max_len) { tcp_close(); return -1; }
    for (size_t i = 0; i < got; ++i) out_buf[i] = head[body_off + i];

    while (!has_len || got < declared) {
        if (got == max_len) {
            uint8_t probe;
            int n = tcp_recv(&probe, 1, NET_POLL_LIMIT);
            tcp_close();
            if (n == 0 && (!has_len || got == declared)) { *out_len = got; return 0; }
            return -1;
        }
        size_t want = max_len - got;
        if (has_len && declared - got < want) want = declared - got;
        int n = tcp_recv(out_buf + got, want, NET_POLL_LIMIT);
        if (n < 0) { tcp_close(); return -1; }
        if (n == 0) break;
        got += (size_t)n;
    }
    tcp_close();
    if (has_len && got != declared) return -1;
    *out_len = got;
    return 0;
}

static int pkg_http_download(const char *host, uint16_t port, const char *path,
                             const char *dest_path, size_t max_len,
                             size_t *out_len) {
    if (!host || !path || !dest_path || !out_len || max_len == 0) return -1;
    *out_len = 0;
    if (!app_fs_stream_available()) return -1;
    if (http_open(host, port, path) != 0) return -1;

    static uint8_t head[PKG_HTTP_HDR_MAX];
    static uint8_t chunk[PKG_HTTP_CHUNK];
    size_t total = 0, body_off = 0, declared = 0;
    int has_len = 0;
    if (http_read_head(head, sizeof(head), &total, &body_off,
                       &declared, &has_len) != 0) {
        tcp_close();
        return -1;
    }
    if (has_len && declared > max_len) { tcp_close(); return -1; }

    if (app_fs_stream_begin(dest_path) != 0) {
        tcp_close();
        return -1;
    }

    int ok = 1;
    size_t got = 0;
    size_t first = total - body_off;
    if (first > max_len) ok = 0;
    if (ok && first) {
        if (app_fs_stream_write(head + body_off, first) != 0) ok = 0;
        else got = first;
    }

    while (ok && (!has_len || got < declared)) {
        if (got == max_len) {
            uint8_t probe;
            int n = tcp_recv(&probe, 1, NET_POLL_LIMIT);
            if (n == 0) break;
            ok = 0;
            break;
        }
        size_t want = sizeof(chunk);
        if (has_len && declared - got < want) want = declared - got;
        if (max_len - got < want) want = max_len - got;
        int n = tcp_recv(chunk, want, NET_POLL_LIMIT);
        if (n < 0) { ok = 0; break; }
        if (n == 0) break;
        if (app_fs_stream_write(chunk, (size_t)n) != 0) { ok = 0; break; }
        got += (size_t)n;
    }
    tcp_close();

    if (ok && has_len && got != declared) ok = 0;
    if (!ok) {
        app_fs_stream_abort();
        return -1;
    }
    if (app_fs_stream_end() != 0) {
        app_fs_stream_abort();
        return -1;
    }
    *out_len = got;
    return 0;
}

void pkg_backend_net_init(void) {
    pkg_set_http_get(pkg_http_get);
    pkg_set_http_download(pkg_http_download);
}
