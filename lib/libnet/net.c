#include <proshivkaos/net.h>
#include <limits.h>


static int copy4(uint8_t dst[4], const uint8_t src[4]) {
    if (!dst || !src) return -1;
    for (unsigned i = 0; i < 4; ++i) dst[i] = src[i];
    return 0;
}

static int parse_ipv4(const char *text, uint8_t out[4]) {
    unsigned part = 0, value = 0, digits = 0;
    if (!text || !*text || !out) return 0;
    for (const char *p = text;; ++p) {
        char c = *p;
        if (c >= '0' && c <= '9') {
            if (++digits > 3) return 0;
            value = value * 10u + (unsigned)(c - '0');
            if (value > 255u) return 0;
        } else if (c == '.' || c == '\0') {
            if (!digits || part >= 4) return 0;
            out[part++] = (uint8_t)value;
            value = 0;
            digits = 0;
            if (!c) return part == 4;
        } else return 0;
    }
}

int pos_net_resolve_ipv4(const char *hostname, uint8_t address[4]) {
    if (!hostname || !*hostname || !address) return -POS_EINVAL;
    if (parse_ipv4(hostname, address)) return 0;
    return (int)pos_net_resolve(hostname, address);
}

int pos_net_connect_ipv4(pos_net_stream_t *stream,
                         const uint8_t address[4], uint16_t port) {
    if (!stream || !address || !port) return -POS_EINVAL;
    stream->fd = -1;
    stream->connected = 0;
    long fd = pos_socket(POS_AF_INET, POS_SOCK_STREAM | POS_SOCK_CLOEXEC,
                         POS_IPPROTO_TCP);
    if (fd < 0) return (int)fd;
    struct pos_sockaddr_in sa = {0};
    sa.sin_family = POS_AF_INET;
    sa.sin_port = port; /* ABI uses host byte order; tcp.c encodes network order. */
    copy4(sa.sin_addr, address);
    long rc = pos_connect((int)fd, &sa);
    if (rc < 0) {
        (void)pos_close((int)fd);
        return (int)rc;
    }
    stream->fd = (int)fd;
    stream->connected = 1;
    return 0;
}

int pos_net_connect_host(pos_net_stream_t *stream,
                         const char *hostname, uint16_t port) {
    uint8_t address[4];
    int rc = pos_net_resolve_ipv4(hostname, address);
    if (rc < 0) return rc;
    return pos_net_connect_ipv4(stream, address, port);
}

long pos_net_stream_send(pos_net_stream_t *stream,
                         const void *data, size_t length) {
    if (!stream || stream->fd < 0 || !stream->connected) return -POS_ENOTCONN;
    if (!data && length) return -POS_EFAULT;
    return pos_send(stream->fd, data, length, 0);
}

long pos_net_stream_recv(pos_net_stream_t *stream,
                         void *data, size_t capacity, long wait_ms) {
    if (!stream || stream->fd < 0 || !stream->connected) return -POS_ENOTCONN;
    if (!data && capacity) return -POS_EFAULT;
    if (wait_ms >= 0) {
        struct pos_pollfd pfd = { .fd = stream->fd, .events = POS_POLLIN };
        long ready = pos_poll(&pfd, 1, wait_ms > INT_MAX ? INT_MAX : (int)wait_ms);
        if (ready == 0) return -POS_ETIMEDOUT;
        if (ready < 0) return ready;
        if (pfd.revents & (POS_POLLERR | POS_POLLHUP | POS_POLLNVAL)) {
            /* recv is still called below so buffered data can be drained. */
        }
        long n = pos_recv(stream->fd, data, capacity, POS_MSG_DONTWAIT);
        return n;
    }
    return pos_recv(stream->fd, data, capacity, 0);
}

void pos_net_stream_close(pos_net_stream_t *stream) {
    if (!stream) return;
    if (stream->fd >= 0) {
        (void)pos_shutdown(stream->fd, POS_SHUT_RDWR);
        (void)pos_close(stream->fd);
    }
    stream->fd = -1;
    stream->connected = 0;
}

static int ws_send_cb(void *ctx, const void *data, size_t length) {
    pos_net_stream_t *stream = (pos_net_stream_t *)ctx;
    long n = pos_net_stream_send(stream, data, length);
    if (n > INT_MAX) return -1;
    return (int)n;
}
static int ws_recv_cb(void *ctx, void *data, size_t capacity, long wait) {
    pos_net_stream_t *stream = (pos_net_stream_t *)ctx;
    long n = pos_net_stream_recv(stream, data, capacity, wait);
    if (n == -POS_EAGAIN || n == -POS_ETIMEDOUT || n == -POS_EINTR)
        return -1;
    if (n > INT_MAX) return -1;
    return (int)n;
}
static void ws_close_cb(void *ctx) { pos_net_stream_close((pos_net_stream_t *)ctx); }
static int ws_random_cb(void *ctx, void *data, size_t length) {
    (void)ctx;
    long n = pos_getrandom(data, length, 0);
    return n == (long)length ? 0 : -1;
}
void pos_net_stream_ws_io(pos_net_stream_t *stream, pos_ws_io_t *io) {
    if (!io) return;
    io->ctx = stream;
    io->send = ws_send_cb;
    io->recv = ws_recv_cb;
    io->close = ws_close_cb;
    io->random = ws_random_cb;
}

static int tls_send_cb(void *ctx, const uint8_t *data, size_t length) {
    pos_net_stream_t *stream = (pos_net_stream_t *)ctx;
    size_t off = 0;
    while (off < length) {
        long n = pos_net_stream_send(stream, data + off, length - off);
        if (n <= 0 || (size_t)n > length - off) return -1;
        off += (size_t)n;
    }
    return 0; /* net/tls.c expects 0 only after the complete record is sent. */
}
static int tls_recv_cb(void *ctx, uint8_t *buffer, size_t capacity, long wait) {
    pos_net_stream_t *stream = (pos_net_stream_t *)ctx;
    long n = pos_net_stream_recv(stream, buffer, capacity, wait);
    if (n == -POS_ETIMEDOUT || n == -POS_EAGAIN || n == -POS_EINTR)
        return POS_TLS_RECV_TIMEOUT;
    if (n > INT_MAX) return -1;
    return (int)n;
}
void pos_net_stream_tls_io(pos_net_stream_t *stream, pos_tls_io_t *io) {
    if (!io) return;
    io->ctx = stream;
    io->send = tls_send_cb;
    io->recv = tls_recv_cb;
}

static int wss_send_cb(void *ctx, const void *data, size_t length) {
    pos_net_wss_adapter_t *adapter = (pos_net_wss_adapter_t *)ctx;
    if (!adapter || !adapter->tls) return -1;
    int n = pos_tls_send(adapter->tls, data, length);
    return n < 0 ? -1 : n;
}
static int wss_recv_cb(void *ctx, void *data, size_t capacity, long wait) {
    pos_net_wss_adapter_t *adapter = (pos_net_wss_adapter_t *)ctx;
    if (!adapter || !adapter->tls) return -1;
    int n = pos_tls_recv(adapter->tls, data, capacity, wait);
    return n < 0 ? -1 : n;
}
static void wss_close_cb(void *ctx) {
    pos_net_wss_adapter_t *adapter = (pos_net_wss_adapter_t *)ctx;
    if (!adapter) return;
    if (adapter->tls) pos_tls_close(adapter->tls);
    if (adapter->stream) pos_net_stream_close(adapter->stream);
    adapter->tls = 0;
    adapter->stream = 0;
}
static int wss_random_cb(void *ctx, void *data, size_t length) {
    return ws_random_cb(ctx, data, length);
}
void pos_net_wss_ws_io(pos_net_wss_adapter_t *adapter, pos_ws_io_t *io) {
    if (!io) return;
    io->ctx = adapter;
    io->send = wss_send_cb;
    io->recv = wss_recv_cb;
    io->close = wss_close_cb;
    io->random = wss_random_cb;
}
