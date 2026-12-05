/* net/http.h — клиент HTTP/1.1 и HTTPS (поверх net/tls.h и net/tcp.h). */
#ifndef NET_HTTP_H
#define NET_HTTP_H

#include <stdint.h>
#include <stddef.h>

#define HTTP_OK           0
#define HTTP_ERR_URL     -1
#define HTTP_ERR_DNS     -2
#define HTTP_ERR_CONNECT -3
#define HTTP_ERR_TLS     -4
#define HTTP_ERR_IO      -5
#define HTTP_ERR_PROTO   -6
#define HTTP_ERR_ABORT   -7
#define HTTP_ERR_MEM     -8

typedef struct {
    int      is_https;
    char     host[128];
    uint16_t port;
    char     path[256];
} http_url_t;

typedef struct {
    int    status_code;
    size_t total_len;
    char   location[256];
    int    chunked;
    long   content_length;
} http_resp_t;

/* Колбэк приёма тела ответа: вернуть 0 чтобы продолжить, != 0 чтобы прервать. */
typedef int (*http_body_cb_t)(void *ctx, const uint8_t *data, size_t len);

/* Разобрать URL вида http[s]://host[:port][/path]. 0 — успех. */
int http_parse_url(const char *url, http_url_t *out);

/* Выполнить HTTP/HTTPS запрос (GET или POST, с авто-редиректами до 5 раз).
 * Если body_cb != NULL, тело передаётся порциями в колбэк.
 * Если out_buf != NULL, тело складывается в out_buf (до out_max байт). */
int http_request(const char *method, const char *url,
                 const char *content_type, const uint8_t *req_body, size_t req_len,
                 http_resp_t *resp, http_body_cb_t body_cb, void *cb_ctx,
                 uint8_t *out_buf, size_t out_max);

const char *http_strerror(int err);

#endif
