#ifndef JMSG_CLIENT_H
#define JMSG_CLIENT_H

#include <stdint.h>
#include <proshivkaos/net.h>
#include <proshivkaos/websocket.h>
#include <proshivkaos/tls.h>

typedef struct {
    char host[256];
    char path[256];
    uint16_t port;
    int use_tls;
    char nickname[64];
    size_t max_message_bytes;
} jmsg_config_t;

typedef struct {
    pos_net_stream_t stream;
    pos_tls_conn_t tls;
    pos_net_wss_adapter_t wss;
    pos_ws_t websocket;
    pos_ws_io_t ws_io;
    int use_tls;
    int connected;
} jmsg_client_t;

int jmsg_client_connect(jmsg_client_t *client, const jmsg_config_t *config);
int jmsg_client_send_join(jmsg_client_t *client, const char *nickname);
int jmsg_client_send_message(jmsg_client_t *client, const char *message);
int jmsg_client_receive(jmsg_client_t *client, char *buffer, size_t capacity,
                        size_t *length, long wait_ms);
void jmsg_client_close(jmsg_client_t *client);

#endif
