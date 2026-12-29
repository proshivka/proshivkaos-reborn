#include <proshivkaos/net.h>

int userland_net_api_compile_check(void) {
    pos_net_stream_t stream = { .fd = -1, .connected = 0 };
    pos_ws_io_t ws_io;
    pos_tls_io_t tls_io;
    pos_net_wss_adapter_t adapter = { &stream, 0 };
    pos_net_stream_ws_io(&stream, &ws_io);
    pos_net_stream_tls_io(&stream, &tls_io);
    pos_net_wss_ws_io(&adapter, &ws_io);
    return (int)(sizeof(pos_tls_conn_t) + sizeof(pos_ws_t));
}
