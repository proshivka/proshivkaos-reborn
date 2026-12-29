#ifndef PROSHIVKAOS_NET_H
#define PROSHIVKAOS_NET_H
#include <stddef.h>
#include <stdint.h>
#include <proshivkaos/syscall.h>
#include <proshivkaos/websocket.h>
#include <proshivkaos/tls.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int fd;
    int connected;
} pos_net_stream_t;

typedef struct {
    pos_net_stream_t *stream;
    pos_tls_conn_t *tls;
} pos_net_wss_adapter_t;

/* IPv4 TCP client. All functions return 0/nonnegative byte counts on success,
 * or a negative proshivkaOS errno value on failure. Ports are host-order. */
int pos_net_resolve_ipv4(const char *hostname, uint8_t address[4]);
int pos_net_connect_ipv4(pos_net_stream_t *stream,
                         const uint8_t address[4], uint16_t port);
int pos_net_connect_host(pos_net_stream_t *stream,
                         const char *hostname, uint16_t port);
long pos_net_stream_send(pos_net_stream_t *stream,
                         const void *data, size_t length);
long pos_net_stream_recv(pos_net_stream_t *stream,
                         void *data, size_t capacity, long wait_ms);
void pos_net_stream_close(pos_net_stream_t *stream);

/* Ready-to-use callback tables for libwebsocket and the TLS engine. */
void pos_net_stream_ws_io(pos_net_stream_t *stream, pos_ws_io_t *io);
void pos_net_stream_tls_io(pos_net_stream_t *stream, pos_tls_io_t *io);
void pos_net_wss_ws_io(pos_net_wss_adapter_t *adapter, pos_ws_io_t *io);

#ifdef __cplusplus
}
#endif
#endif
