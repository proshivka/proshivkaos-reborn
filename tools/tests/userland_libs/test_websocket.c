#include <proshivkaos/websocket.h>

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct mock {
    unsigned char rx[4096];
    size_t rx_len, rx_pos;
    unsigned char tx[8192];
    size_t tx_len;
    unsigned random_value;
};

static int mock_send(void *ctx, const void *data, size_t len) {
    struct mock *m = (struct mock *)ctx;
    if (m->tx_len + len > sizeof(m->tx)) return -1;
    memcpy(m->tx + m->tx_len, data, len);
    m->tx_len += len;
    return (int)len;
}

static int mock_recv(void *ctx, void *data, size_t max, long wait) {
    struct mock *m = (struct mock *)ctx;
    (void)wait;
    if (m->rx_pos >= m->rx_len) return 0;
    size_t n = m->rx_len - m->rx_pos;
    if (n > max) n = max;
    /* Deliberately return small chunks to exercise exact-read handling. */
    if (n > 3) n = 3;
    memcpy(data, m->rx + m->rx_pos, n);
    m->rx_pos += n;
    return (int)n;
}

static int mock_random(void *ctx, void *data, size_t len) {
    struct mock *m = (struct mock *)ctx;
    unsigned char *p = (unsigned char *)data;
    for (size_t i = 0; i < len; ++i) p[i] = (unsigned char)(m->random_value++);
    return 0;
}

static void append(struct mock *m, const void *data, size_t len) {
    assert(m->rx_len + len <= sizeof(m->rx));
    memcpy(m->rx + m->rx_len, data, len);
    m->rx_len += len;
}

int main(void) {
    struct mock m;
    memset(&m, 0, sizeof(m));
    const char response[] =
        "HTTP/1.1 101 Switching Protocols\r\n"
        "uPgRaDe: WebSocket\r\n"
        "Connection: keep-alive, Upgrade\r\n"
        "Sec-WebSocket-Accept: Bz3qJYTGdOe8gUSpLosEdiLKDrk=\r\n"
        "\r\n";
    append(&m, response, sizeof(response)-1);
    /* ping("p"), then a masked two-frame text message "ok". Servers
     * normally leave frames unmasked; this tolerant test also checks that
     * each fragmented frame restarts its mask offset at zero. */
    const unsigned char frames[] = {
        0x89, 0x01, 'p',
        0x01, 0x81, 1, 2, 3, 4, (unsigned char)('o' ^ 1),
        0x80, 0x81, 9, 8, 7, 6, (unsigned char)('k' ^ 9)
    };
    append(&m, frames, sizeof(frames));

    pos_ws_io_t io = { &m, mock_send, mock_recv, 0, mock_random };
    pos_ws_t ws;
    assert(pos_ws_handshake(&ws, &io, "example.test", 80, "/ws", 1000) == POS_WS_OK);
    assert(ws.connected);
    assert(m.tx_len > 0);
    assert(strstr((const char *)m.tx, "GET /ws HTTP/1.1\r\n") != 0);
    assert(strstr((const char *)m.tx, "Sec-WebSocket-Key: AAECAwQFBgcICQoLDA0ODw==") != 0);

    char message[32]; size_t message_len = 0;
    assert(pos_ws_receive(&ws, message, sizeof(message), &message_len, 1000) == POS_WS_CONTROL);
    assert(pos_ws_receive(&ws, message, sizeof(message), &message_len, 1000) == POS_WS_TEXT);
    assert(message_len == 2 && memcmp(message, "ok", 2) == 0);

    size_t old_tx = m.tx_len;
    assert(pos_ws_send_text(&ws, "hi", 2) == 0);
    assert(m.tx_len > old_tx);
    /* Client frames must set MASK and include a four-byte mask key. */
    assert((m.tx[old_tx] & 0x0f) == 1);
    assert((m.tx[old_tx + 1] & 0x80) != 0);
    assert((m.tx[old_tx + 1] & 0x7f) == 2);
    assert(m.tx_len - old_tx == 8);

    pos_ws_shutdown(&ws);
    puts("WebSocket tests: OK");
    return 0;
}
