#ifndef PROSHIVKAOS_TLS_H
#define PROSHIVKAOS_TLS_H
#include <stddef.h>
#include <stdint.h>
#include <proshivkaos/sha2.h>
#ifdef __cplusplus
extern "C" {
#endif
#define POS_TLS_OK 0
#define POS_TLS_ERR_IO -1
#define POS_TLS_ERR_TIMEOUT -2
#define POS_TLS_ERR_PROTO -3
#define POS_TLS_ERR_CRYPTO -4
#define POS_TLS_ERR_ALERT -5
#define POS_TLS_RECV_TIMEOUT -2

typedef struct {
    int (*send)(void *ctx, const uint8_t *data, size_t length);
    int (*recv)(void *ctx, uint8_t *buffer, size_t capacity, long wait);
    void *ctx;
} pos_tls_io_t;

typedef struct {
    pos_tls_io_t io;
    uint16_t cipher_suite;
    uint8_t key_len;
    uint8_t c_key[32];
    uint8_t c_iv[12];
    uint64_t c_seq;
    uint8_t s_key[32];
    uint8_t s_iv[12];
    uint64_t s_seq;
    uint8_t hs_secret[32];
    uint8_t c_hs_secret[32];
    uint8_t s_hs_secret[32];
    pos_sha256_t transcript;
    uint8_t cert_sha256[32];
    int has_cert;
    uint8_t last_alert_desc;
    uint8_t rec_buf[16640];
    uint8_t pt_buf[16384];
    size_t pt_off;
    size_t pt_len;
    int eof;
} pos_tls_conn_t;

/* SECURITY WARNING: this TLS engine currently does not authenticate the
 * server certificate or hostname. This explicitly named API is for lab and
 * development use only; do not send credentials or sensitive data through it. */
int pos_tls_connect_unverified(pos_tls_conn_t *tls,
                               const pos_tls_io_t *io,
                               const char *server_name);
int pos_tls_send(pos_tls_conn_t *tls, const void *data, size_t length);
int pos_tls_recv(pos_tls_conn_t *tls, void *buffer, size_t capacity, long wait);
void pos_tls_close(pos_tls_conn_t *tls);
const char *pos_tls_strerror(int error);
#ifdef __cplusplus
}
#endif
#endif
