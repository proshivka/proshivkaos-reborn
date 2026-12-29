#include <proshivkaos/tls.h>
#include "../../net/tls.h"

_Static_assert(sizeof(pos_tls_io_t) == sizeof(tls_io_t), "TLS I/O ABI mismatch");
_Static_assert(sizeof(pos_tls_conn_t) == sizeof(tls_conn_t), "TLS connection ABI mismatch");
_Static_assert(offsetof(pos_tls_conn_t, transcript) == offsetof(tls_conn_t, transcript), "TLS transcript ABI mismatch");

int pos_tls_connect_unverified(pos_tls_conn_t *tls,
                               const pos_tls_io_t *io,
                               const char *server_name) {
    if (!tls || !io || !io->send || !io->recv || !server_name) return TLS_ERR_PROTO;
    return tls_connect((tls_conn_t *)(void *)tls,
                       (const tls_io_t *)(const void *)io, server_name);
}
int pos_tls_send(pos_tls_conn_t *tls, const void *data, size_t length) {
    if (!tls) return TLS_ERR_PROTO;
    return tls_send((tls_conn_t *)(void *)tls, data, length);
}
int pos_tls_recv(pos_tls_conn_t *tls, void *buffer, size_t capacity, long wait) {
    if (!tls) return TLS_ERR_PROTO;
    return tls_recv((tls_conn_t *)(void *)tls, buffer, capacity, wait);
}
void pos_tls_close(pos_tls_conn_t *tls) {
    if (tls) tls_close((tls_conn_t *)(void *)tls);
}
const char *pos_tls_strerror(int error) { return tls_strerror(error); }

#include "../../net/ssh/sha2.h"
void pos_sha256_init(pos_sha256_t *ctx) { sha256_init((sha256_t *)(void *)ctx); }
void pos_sha256_update(pos_sha256_t *ctx, const void *data, size_t length) { sha256_update((sha256_t *)(void *)ctx, data, length); }
void pos_sha256_final(pos_sha256_t *ctx, uint8_t out[32]) { sha256_final((sha256_t *)(void *)ctx, out); }
void pos_sha256(const void *data, size_t length, uint8_t out[32]) { sha256(data, length, out); }
void pos_sha512_init(pos_sha512_t *ctx) { sha512_init((sha512_t *)(void *)ctx); }
void pos_sha512_update(pos_sha512_t *ctx, const void *data, size_t length) { sha512_update((sha512_t *)(void *)ctx, data, length); }
void pos_sha512_final(pos_sha512_t *ctx, uint8_t out[64]) { sha512_final((sha512_t *)(void *)ctx, out); }
void pos_sha512(const void *data, size_t length, uint8_t out[64]) { sha512(data, length, out); }
