#include "client.h"
#include "protocol.h"

int jmsg_client_connect(jmsg_client_t *client, const jmsg_config_t *config) {
    if (!client || !config || !config->host[0] || !config->path[0] ||
        !config->port) return -1;
    client->stream.fd = -1;
    client->stream.connected = 0;
    client->connected = 0;
    client->use_tls = config->use_tls;

    int rc = pos_net_connect_host(&client->stream, config->host, config->port);
    if (rc < 0) return rc;

    if (config->use_tls) {
        pos_tls_io_t tls_io;
        pos_net_stream_tls_io(&client->stream, &tls_io);
        rc = pos_tls_connect_unverified(&client->tls, &tls_io, config->host);
        if (rc != POS_TLS_OK) {
            pos_net_stream_close(&client->stream);
            return rc;
        }
        client->wss.stream = &client->stream;
        client->wss.tls = &client->tls;
        pos_net_wss_ws_io(&client->wss, &client->ws_io);
    } else {
        pos_net_stream_ws_io(&client->stream, &client->ws_io);
    }

    rc = pos_ws_handshake(&client->websocket, &client->ws_io,
                          config->host, config->port, config->path, 10000);
    if (rc < 0) {
        if (config->use_tls) pos_tls_close(&client->tls);
        pos_net_stream_close(&client->stream);
        return rc;
    }
    client->connected = 1;
    return 0;
}

int jmsg_client_send_join(jmsg_client_t *client, const char *nickname) {
    char payload[256];
    size_t length = 0;
    if (!client || !client->connected || jmsg_validate_nick(nickname) != 0)
        return -1;
    if (jmsg_encode_join(nickname, payload, sizeof(payload), &length) != 0)
        return -1;
    return pos_ws_send_text(&client->websocket, payload, length);
}

int jmsg_client_send_message(jmsg_client_t *client, const char *message) {
    char payload[JMSG_MAX_MESSAGE_BYTES + 128];
    size_t length = 0;
    if (!client || !client->connected ||
        jmsg_validate_text(message, JMSG_MAX_MESSAGE_BYTES) != 0) return -1;
    if (jmsg_encode_message(message, payload, sizeof(payload), &length) != 0)
        return -1;
    return pos_ws_send_text(&client->websocket, payload, length);
}

int jmsg_client_receive(jmsg_client_t *client, char *buffer, size_t capacity,
                        size_t *length, long wait_ms) {
    if (!client || !client->connected) return POS_WS_ERR_STATE;
    return pos_ws_receive(&client->websocket, buffer, capacity, length, wait_ms);
}

void jmsg_client_close(jmsg_client_t *client) {
    if (!client) return;
    if (client->connected) {
        pos_ws_shutdown(&client->websocket);
        client->connected = 0;
    } else if (client->stream.fd >= 0) {
        if (client->use_tls) pos_tls_close(&client->tls);
        pos_net_stream_close(&client->stream);
    }
}
