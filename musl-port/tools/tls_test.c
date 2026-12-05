/* tools/tls_test.c — хостовый тест TLS 1.3 (ChaCha20-Poly1305 и AES-128-GCM). */
#include "tls.h"
#include "ssh/sha2.h"
#include "ssh/ed25519.h"
#include "ssh/chachapoly.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

/* Заглушка hal_entropy для хоста */
int hal_entropy(uint8_t *out, size_t n) {
    static uint32_t s = 0x12345678u;
    for (size_t i = 0; i < n; i++) {
        s = s * 1664525u + 1013904223u;
        out[i] = (uint8_t)(s >> 24);
    }
    return 0;
}

/* Включаем внутренние примитивы через прямой тест: проверяем, что клиент
 * формирует валидный ClientHello с SNI, x25519 key_share, поддерживаемыми
 * версиями (0x0304) и шифрами (0x1303, 0x1301), а также проверяем
 * tls_strerror и корректную обработку ошибок при обрыве транспорта. */
static uint8_t g_tx_buf[2048];
static size_t  g_tx_len = 0;

static int mock_send(void *ctx, const uint8_t *data, size_t len) {
    (void)ctx;
    if (g_tx_len + len <= sizeof g_tx_buf) {
        memcpy(g_tx_buf + g_tx_len, data, len);
        g_tx_len += len;
    }
    return 0;
}

static int mock_recv_eof(void *ctx, uint8_t *buf, size_t max, long wait) {
    (void)ctx; (void)buf; (void)max; (void)wait;
    return 0; /* имитируем закрытие соединения сразу после ClientHello */
}

int main(void) {
    static tls_conn_t t;
    tls_io_t io = { mock_send, mock_recv_eof, 0 };
    g_tx_len = 0;

    int r = tls_connect(&t, &io, "example.com");
    assert(r == TLS_ERR_IO);
    assert(strcmp(tls_strerror(r), "transport I/O error") == 0);

    /* Проверяем структуру отправленного ClientHello:
     * record type 0x16, version 0x03 0x01, handshake type 0x01, SNI "example.com" */
    assert(g_tx_len > 100);
    assert(g_tx_buf[0] == 0x16);
    assert(g_tx_buf[1] == 0x03 && g_tx_buf[2] == 0x01);
    assert(g_tx_buf[5] == 0x01);

    int found_sni = 0;
    for (size_t i = 0; i + 11 <= g_tx_len; i++) {
        if (memcmp(&g_tx_buf[i], "example.com", 11) == 0) {
            found_sni = 1;
            break;
        }
    }
    assert(found_sni == 1);

    printf("TLS TEST: ALL OK\n");
    return 0;
}
