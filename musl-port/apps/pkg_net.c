/* apps/pkg_net.c — HTTP-клиент для пакетного менеджера (профили с сетью). */
#include "pkg.h"
#include "netcore.h"
#include "dns.h"
#include "tcp.h"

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

static int pkg_http_get(const char *host, uint16_t port, const char *path,
                        uint8_t *out_buf, size_t max_len, size_t *out_len) {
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

    if (tcp_send(req, rl) < 0) {
        tcp_close();
        return -1;
    }

    static uint8_t raw[16384 + 512];
    size_t total = 0;
    while (total < sizeof(raw)) {
        int n = tcp_recv(raw + total, sizeof(raw) - total, NET_POLL_LIMIT);
        if (n <= 0) break;
        total += (size_t)n;
    }
    tcp_close();

    /* Ищем конец HTTP-заголовков "\r\n\r\n" */
    size_t body_off = 0;
    int found = 0;
    for (size_t i = 0; i + 3 < total; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            body_off = i + 4;
            found = 1;
            break;
        }
    }
    if (!found) return -1;

    /* Проверяем статус 200 OK */
    if (total < 12 || raw[9] != '2' || raw[10] != '0' || raw[11] != '0') return -1;

    size_t body_len = total - body_off;
    if (body_len > max_len) body_len = max_len;
    for (size_t i = 0; i < body_len; i++) out_buf[i] = raw[body_off + i];
    *out_len = body_len;
    return 0;
}

void pkg_backend_net_init(void) {
    pkg_set_http_get(pkg_http_get);
}
