/* net/http.c — клиент HTTP/1.1 и HTTPS (TLS 1.3) с поддержкой chunked и редиректов. */
#include "http.h"
#include "tls.h"
#include "tcp.h"
#include "dns.h"
#include "netcore.h"
#include "hal.h"

static size_t h_strlen(const char *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

static void h_strcpy(char *dst, const char *src, size_t max) {
    if (!dst || max == 0) return;
    size_t i = 0;
    while (src && src[i] && i < max - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void h_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}

static char to_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int h_strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char ca = to_lower(a[i]), cb = to_lower(b[i]);
        if (ca != cb) return (unsigned char)ca - (unsigned char)cb;
        if (!ca) return 0;
    }
    return 0;
}

static int h_strcasestr(const char *hay, const char *needle) {
    size_t nl = h_strlen(needle);
    if (nl == 0) return 1;
    for (size_t i = 0; hay[i]; i++) {
        if (h_strncasecmp(&hay[i], needle, nl) == 0) return 1;
    }
    return 0;
}

static void h_append(char *dst, size_t *len, size_t max, const char *s) {
    while (*s && *len < max - 1) dst[(*len)++] = *s++;
    dst[*len] = '\0';
}

static void h_append_dec(char *dst, size_t *len, size_t max, size_t v) {
    char tmp[24];
    int n = 0;
    do { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; } while (v);
    while (n > 0 && *len < max - 1) dst[(*len)++] = tmp[--n];
    dst[*len] = '\0';
}

int http_parse_url(const char *url, http_url_t *out) {
    if (!url || !out) return HTTP_ERR_URL;
    out->is_https = 0;
    out->port = 80;
    out->host[0] = '\0';
    out->path[0] = '\0';

    const char *p = url;
    if (h_strncasecmp(p, "https://", 8) == 0) {
        out->is_https = 1;
        out->port = 443;
        p += 8;
    } else if (h_strncasecmp(p, "http://", 7) == 0) {
        out->is_https = 0;
        out->port = 80;
        p += 7;
    }

    size_t hi = 0;
    while (*p && *p != '/' && *p != ':') {
        if (hi < sizeof out->host - 1) out->host[hi++] = *p;
        p++;
    }
    out->host[hi] = '\0';
    if (hi == 0) return HTTP_ERR_URL;

    if (*p == ':') {
        p++;
        unsigned pv = 0;
        if (*p < '0' || *p > '9') return HTTP_ERR_URL;
        while (*p >= '0' && *p <= '9') {
            pv = pv * 10u + (unsigned)(*p - '0');
            if (pv > 65535u) return HTTP_ERR_URL;
            p++;
        }
        if (pv == 0) return HTTP_ERR_URL;
        out->port = (uint16_t)pv;
    }

    if (*p == '/') h_strcpy(out->path, p, sizeof out->path);
    else           h_strcpy(out->path, "/", sizeof out->path);
    return HTTP_OK;
}

static int parse_ip4(const char *s, uint8_t out[4]) {
    for (int i = 0; i < 4; i++) {
        if (*s < '0' || *s > '9') return -1;
        unsigned v = 0;
        while (*s >= '0' && *s <= '9') {
            v = v * 10u + (unsigned)(*s - '0');
            if (v > 255u) return -1;
            s++;
        }
        out[i] = (uint8_t)v;
        if (i < 3) { if (*s != '.') return -1; s++; }
    }
    return *s == '\0' ? 0 : -1;
}

static int resolve_ip(const char *host, uint8_t ip[4]) {
    if (parse_ip4(host, ip) == 0) return 0;
    int r = dns_resolve(host, ip);
    if (net_aborted()) return HTTP_ERR_ABORT;
    return r == DNS_OK ? HTTP_OK : HTTP_ERR_DNS;
}

static int tls_cb_send(void *ctx, const uint8_t *d, size_t n) {
    (void)ctx;
    return tcp_send(d, n) == (int)n ? 0 : -1;
}

static int tls_cb_recv(void *ctx, uint8_t *b, size_t max, long wait) {
    (void)ctx;
    int r = tcp_recv(b, max, wait);
    if (r >= 0) return r;
    return r == TCP_ERR_TIMEOUT ? TLS_RECV_TIMEOUT : -1;
}

/* ---------------- Декодер заголовков и chunked ---------------- */

static void parse_header_line(const char *line, http_resp_t *resp) {
    if (h_strncasecmp(line, "HTTP/", 5) == 0) {
        const char *sp = line;
        while (*sp && *sp != ' ') sp++;
        while (*sp == ' ') sp++;
        int code = 0;
        while (*sp >= '0' && *sp <= '9') code = code * 10 + (*sp++ - '0');
        resp->status_code = code;
        return;
    }
    if (h_strncasecmp(line, "Content-Length:", 15) == 0) {
        const char *v = line + 15;
        while (*v == ' ' || *v == '\t') v++;
        long len = 0;
        while (*v >= '0' && *v <= '9') len = len * 10 + (*v++ - '0');
        resp->content_length = len;
        return;
    }
    if (h_strncasecmp(line, "Transfer-Encoding:", 18) == 0) {
        if (h_strcasestr(line + 18, "chunked")) resp->chunked = 1;
        return;
    }
    if (h_strncasecmp(line, "Location:", 9) == 0) {
        const char *v = line + 9;
        while (*v == ' ' || *v == '\t') v++;
        h_strcpy(resp->location, v, sizeof resp->location);
    }
}

typedef struct {
    int    state; /* 0: read size, 1: read data, 2: read crlf after data, 3: done */
    size_t rem;
    char   line[32];
    size_t lpos;
} chunk_dec_t;

static int emit_body(http_resp_t *resp, http_body_cb_t cb, void *cb_ctx,
                     uint8_t *out_buf, size_t out_max, const uint8_t *d, size_t n) {
    if (n == 0) return 0;
    if (out_buf && resp->total_len < out_max) {
        size_t space = out_max - resp->total_len;
        size_t copy = n < space ? n : space;
        h_memcpy(out_buf + resp->total_len, d, copy);
    }
    resp->total_len += n;
    if (cb && cb(cb_ctx, d, n) != 0) return -1;
    return 0;
}

static int feed_chunked(chunk_dec_t *cd, http_resp_t *resp,
                        http_body_cb_t cb, void *cb_ctx,
                        uint8_t *out_buf, size_t out_max,
                        const uint8_t *d, size_t n) {
    size_t i = 0;
    while (i < n && cd->state != 3) {
        if (cd->state == 0) {
            char c = (char)d[i++];
            if (c == '\r') continue;
            if (c == '\n') {
                cd->line[cd->lpos] = '\0';
                size_t sz = 0;
                for (size_t j = 0; cd->line[j] && cd->line[j] != ';'; j++) {
                    char ch = cd->line[j];
                    int v = -1;
                    if (ch >= '0' && ch <= '9') v = ch - '0';
                    else if (ch >= 'a' && ch <= 'f') v = 10 + (ch - 'a');
                    else if (ch >= 'A' && ch <= 'F') v = 10 + (ch - 'A');
                    if (v >= 0) sz = (sz << 4) | (size_t)v;
                }
                cd->lpos = 0;
                if (sz == 0) { cd->state = 3; break; }
                cd->rem = sz;
                cd->state = 1;
            } else if (cd->lpos < sizeof cd->line - 1) {
                cd->line[cd->lpos++] = c;
            }
        } else if (cd->state == 1) {
            size_t avail = n - i;
            size_t take = avail < cd->rem ? avail : cd->rem;
            if (emit_body(resp, cb, cb_ctx, out_buf, out_max, &d[i], take) != 0) return -1;
            i += take;
            cd->rem -= take;
            if (cd->rem == 0) cd->state = 2;
        } else if (cd->state == 2) {
            char c = (char)d[i++];
            if (c == '\n') cd->state = 0;
        }
    }
    return 0;
}

static int http_once(const char *method, const http_url_t *u,
                     const char *content_type, const uint8_t *req_body, size_t req_len,
                     http_resp_t *resp, http_body_cb_t body_cb, void *cb_ctx,
                     uint8_t *out_buf, size_t out_max) {
    resp->status_code = 0;
    resp->total_len = 0;
    resp->location[0] = '\0';
    resp->chunked = 0;
    resp->content_length = -1;

    uint8_t ip[4];
    int r = resolve_ip(u->host, ip);
    if (r != HTTP_OK) return r;

    if (tcp_connect(ip, u->port) != TCP_OK) {
        return net_aborted() ? HTTP_ERR_ABORT : HTTP_ERR_CONNECT;
    }

    tls_conn_t *tls = 0;
    if (u->is_https) {
        tls = (tls_conn_t *)hal_mem_alloc(sizeof *tls);
        if (!tls) { tcp_close(); return HTTP_ERR_MEM; }
        tls_io_t io = { tls_cb_send, tls_cb_recv, 0 };
        if (tls_connect(tls, &io, u->host) != TLS_OK) {
            hal_mem_free(tls);
            tcp_close();
            return net_aborted() ? HTTP_ERR_ABORT : HTTP_ERR_TLS;
        }
    }

    char hdr[640];
    size_t hl = 0;
    hdr[0] = '\0';
    h_append(hdr, &hl, sizeof hdr, method);
    h_append(hdr, &hl, sizeof hdr, " ");
    h_append(hdr, &hl, sizeof hdr, u->path);
    h_append(hdr, &hl, sizeof hdr, " HTTP/1.1\r\nHost: ");
    h_append(hdr, &hl, sizeof hdr, u->host);
    h_append(hdr, &hl, sizeof hdr, "\r\nUser-Agent: proshivkaos/1.0\r\nAccept: */*\r\nConnection: close\r\n");
    if (req_body && req_len > 0) {
        if (content_type) {
            h_append(hdr, &hl, sizeof hdr, "Content-Type: ");
            h_append(hdr, &hl, sizeof hdr, content_type);
            h_append(hdr, &hl, sizeof hdr, "\r\n");
        }
        h_append(hdr, &hl, sizeof hdr, "Content-Length: ");
        h_append_dec(hdr, &hl, sizeof hdr, req_len);
        h_append(hdr, &hl, sizeof hdr, "\r\n");
    }
    h_append(hdr, &hl, sizeof hdr, "\r\n");

    int sr = tls ? tls_send(tls, hdr, hl) : tcp_send(hdr, hl);
    if (sr < 0) {
        if (tls) { tls_close(tls); hal_mem_free(tls); }
        tcp_close();
        return net_aborted() ? HTTP_ERR_ABORT : HTTP_ERR_IO;
    }
    if (req_body && req_len > 0) {
        sr = tls ? tls_send(tls, req_body, req_len) : tcp_send(req_body, req_len);
        if (sr < 0) {
            if (tls) { tls_close(tls); hal_mem_free(tls); }
            tcp_close();
            return net_aborted() ? HTTP_ERR_ABORT : HTTP_ERR_IO;
        }
    }

    uint8_t buf[1024];
    char hline[512];
    size_t hpos = 0;
    int in_hdr = 1;
    int is_redir = 0;
    chunk_dec_t cd = { 0, 0, {0}, 0 };
    int rc = HTTP_OK;

    for (;;) {
        int n = tls ? tls_recv(tls, buf, sizeof buf, NET_POLL_LIMIT)
                    : tcp_recv(buf, sizeof buf, NET_POLL_LIMIT);
        if (n < 0) { rc = net_aborted() ? HTTP_ERR_ABORT : HTTP_ERR_IO; break; }
        if (n == 0) break;

        size_t off = 0;
        if (in_hdr) {
            while (off < (size_t)n && in_hdr) {
                char c = (char)buf[off++];
                if (c == '\r') continue;
                if (c == '\n') {
                    hline[hpos] = '\0';
                    if (hpos == 0) {
                        in_hdr = 0;
                        is_redir = (resp->status_code == 301 || resp->status_code == 302 ||
                                    resp->status_code == 303 || resp->status_code == 307 ||
                                    resp->status_code == 308);
                    } else {
                        parse_header_line(hline, resp);
                    }
                    hpos = 0;
                } else if (hpos < sizeof hline - 1) {
                    hline[hpos++] = c;
                }
            }
        }
        if (!in_hdr && off < (size_t)n && !is_redir) {
            const uint8_t *body = &buf[off];
            size_t blen = (size_t)n - off;
            if (resp->chunked) {
                if (feed_chunked(&cd, resp, body_cb, cb_ctx, out_buf, out_max, body, blen) != 0) {
                    rc = HTTP_ERR_ABORT;
                    break;
                }
                if (cd.state == 3) break;
            } else {
                if (emit_body(resp, body_cb, cb_ctx, out_buf, out_max, body, blen) != 0) {
                    rc = HTTP_ERR_ABORT;
                    break;
                }
                if (resp->content_length >= 0 && resp->total_len >= (size_t)resp->content_length) {
                    break;
                }
            }
        }
        if (is_redir) break;
    }

    if (tls) { tls_close(tls); hal_mem_free(tls); }
    tcp_close();
    return rc;
}

int http_request(const char *method, const char *url,
                 const char *content_type, const uint8_t *req_body, size_t req_len,
                 http_resp_t *resp, http_body_cb_t body_cb, void *cb_ctx,
                 uint8_t *out_buf, size_t out_max) {
    http_url_t u;
    if (http_parse_url(url, &u) != HTTP_OK) return HTTP_ERR_URL;

    for (int hop = 0; hop < 5; hop++) {
        int r = http_once(method, &u, content_type, req_body, req_len,
                          resp, body_cb, cb_ctx, out_buf, out_max);
        if (r != HTTP_OK) return r;
        int code = resp->status_code;
        if ((code == 301 || code == 302 || code == 303 || code == 307 || code == 308) &&
            resp->location[0]) {
            if (h_strncasecmp(resp->location, "http://", 7) == 0 ||
                h_strncasecmp(resp->location, "https://", 8) == 0) {
                if (http_parse_url(resp->location, &u) != HTTP_OK) return HTTP_ERR_URL;
            } else if (resp->location[0] == '/') {
                h_strcpy(u.path, resp->location, sizeof u.path);
            } else {
                return HTTP_OK;
            }
            if (code == 303) { method = "GET"; req_body = 0; req_len = 0; }
            continue;
        }
        return HTTP_OK;
    }
    return HTTP_ERR_PROTO;
}

const char *http_strerror(int err) {
    switch (err) {
        case HTTP_OK:          return "ok";
        case HTTP_ERR_URL:     return "invalid URL";
        case HTTP_ERR_DNS:     return "DNS resolve failed";
        case HTTP_ERR_CONNECT: return "TCP connect failed";
        case HTTP_ERR_TLS:     return "TLS 1.3 handshake failed";
        case HTTP_ERR_IO:      return "network I/O error";
        case HTTP_ERR_PROTO:   return "HTTP protocol error";
        case HTTP_ERR_ABORT:   return "interrupted";
        case HTTP_ERR_MEM:     return "out of memory";
        default:               return "unknown HTTP error";
    }
}
