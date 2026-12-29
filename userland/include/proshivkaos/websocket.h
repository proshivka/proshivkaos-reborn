#ifndef PROSHIVKAOS_WEBSOCKET_H
#define PROSHIVKAOS_WEBSOCKET_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define POS_WS_OK             0
#define POS_WS_ERR_ARGUMENT  -1
#define POS_WS_ERR_IO        -2
#define POS_WS_ERR_HTTP      -3
#define POS_WS_ERR_PROTOCOL  -4
#define POS_WS_ERR_RANDOM    -5
#define POS_WS_ERR_TOO_LARGE -6
#define POS_WS_ERR_STATE     -7
#define POS_WS_ERR_MEMORY    -8

#define POS_WS_TEXT   1
#define POS_WS_BINARY 2
#define POS_WS_CLOSED 0
#define POS_WS_CONTROL 3 /* Ping answered / Pong consumed; no data message. */

#define POS_WS_HTTP_MAX 8192u
#define POS_WS_MAX_FRAME 0x7fffffffu

/* Transport callbacks operate on an already-connected byte stream. A send
 * callback may perform a partial write; the library retries until complete. */
typedef int (*pos_ws_send_fn)(void *ctx, const void *data, size_t len);
/* recv: >0 = bytes read, 0 = EOF, <0 = timeout/error. `wait` is transport-
 * specific (the caller may interpret it as milliseconds or poll iterations). */
typedef int (*pos_ws_recv_fn)(void *ctx, void *data, size_t max, long wait);
typedef void (*pos_ws_close_fn)(void *ctx);
/* Fill data with cryptographically strong random bytes (mask keys and nonce).
 * Return 0 on success. Do not use a predictable PRNG for real network use. */
typedef int (*pos_ws_random_fn)(void *ctx, void *data, size_t len);

typedef struct {
    void *ctx;
    pos_ws_send_fn send;
    pos_ws_recv_fn recv;
    pos_ws_close_fn close;
    pos_ws_random_fn random;
} pos_ws_io_t;

typedef struct {
    pos_ws_io_t io;
    int connected;
    int close_sent;
    uint16_t close_code;
} pos_ws_t;

/* The transport must already be connected to host:port, and TLS must already
 * be active when using wss://. This performs the HTTP/1.1 WebSocket upgrade for path (normally "/ws") and validates the
 * RFC 6455 Sec-WebSocket-Accept response. All client frames are masked. */
int pos_ws_handshake(pos_ws_t *ws, const pos_ws_io_t *io,
                      const char *host, uint16_t port, const char *path,
                      long wait);
int pos_ws_send_text(pos_ws_t *ws, const void *text, size_t len);
int pos_ws_send_binary(pos_ws_t *ws, const void *data, size_t len);
int pos_ws_send_ping(pos_ws_t *ws, const void *data, size_t len);

/* Receives one complete text or binary message. Ping frames are answered with
 * pong automatically; pong frames are ignored. A processed Ping/Pong returns
 * POS_WS_CONTROL so interactive event loops can poll again. Fragmented
 * messages are assembled. Other returns are POS_WS_TEXT, POS_WS_BINARY,
 * POS_WS_CLOSED or an error. */
int pos_ws_receive(pos_ws_t *ws, void *out, size_t out_capacity,
                    size_t *out_len, long wait);
int pos_ws_send_close(pos_ws_t *ws, uint16_t code);
void pos_ws_shutdown(pos_ws_t *ws);

#ifdef __cplusplus
}
#endif
#endif
