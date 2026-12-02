/* net/tls.h — минимальный клиент TLS 1.3 (RFC 8446).
 *
 * Поддерживает:
 *   - Обмен ключами X25519
 *   - Шифры TLS_CHACHA20_POLY1305_SHA256 (0x1303) и TLS_AES_128_GCM_SHA256 (0x1301)
 *   - SNI (Server Name Indication)
 *   - Потоковый ввод/вывод (tls_send / tls_recv / tls_close)
 *
 * Работает поверх произвольных колбэков ввода-вывода (в ядре — поверх tcp.c). */
#ifndef NET_TLS_H
#define NET_TLS_H

#include <stdint.h>
#include <stddef.h>
#include "ssh/sha2.h"

#define TLS_OK             0
#define TLS_ERR_IO        -1
#define TLS_ERR_TIMEOUT   -2
#define TLS_ERR_PROTO     -3
#define TLS_ERR_CRYPTO    -4
#define TLS_ERR_ALERT     -5

#define TLS_RECV_TIMEOUT  -2

typedef struct {
    int  (*send)(void *ctx, const uint8_t *data, size_t len);
    int  (*recv)(void *ctx, uint8_t *buf, size_t max, long wait);
    void  *ctx;
} tls_io_t;

typedef struct {
    tls_io_t io;
    uint16_t cipher_suite;      /* 0x1303 или 0x1301 */
    uint8_t  key_len;           /* 32 (ChaCha20) или 16 (AES-128) */

    uint8_t  c_key[32];
    uint8_t  c_iv[12];
    uint64_t c_seq;

    uint8_t  s_key[32];
    uint8_t  s_iv[12];
    uint64_t s_seq;

    uint8_t  hs_secret[32];
    uint8_t  c_hs_secret[32];
    uint8_t  s_hs_secret[32];
    sha256_t transcript;

    uint8_t  cert_sha256[32];   /* SHA-256 первого сертификата сервера */
    int      has_cert;
    uint8_t  last_alert_desc;

    /* Буферы приёма записи и расшифрованного потока */
    uint8_t  rec_buf[16640];
    uint8_t  pt_buf[16384];
    size_t   pt_off;
    size_t   pt_len;
    int      eof;
} tls_conn_t;

/* Установить TLS 1.3 соединение поверх io с SNI = host. 0 — успех. */
int tls_connect(tls_conn_t *t, const tls_io_t *io, const char *host);

/* Отправить len байт по защищённому каналу. Возвращает len или < 0. */
int tls_send(tls_conn_t *t, const void *data, size_t len);

/* Принять до max байт. > 0 — прочитано, 0 — EOF (close_notify), < 0 — ошибка. */
int tls_recv(tls_conn_t *t, void *buf, size_t max, long wait);

/* Отправить close_notify. */
void tls_close(tls_conn_t *t);

const char *tls_strerror(int err);

#endif
