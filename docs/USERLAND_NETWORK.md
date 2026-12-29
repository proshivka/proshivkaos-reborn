# Userland networking API (x86_64)

This change exposes a minimal IPv4 TCP client API to Ring 3 and builds reusable
`libnet` / `libtls` static libraries. It is intentionally a first network ABI,
not a complete POSIX socket implementation.

## Kernel ABI

`userland/include/proshivkaos/syscall.h` defines these calls:

| Call | Purpose |
|---|---|
| `pos_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)` | Allocate the single TCP stream descriptor |
| `pos_connect(fd, sockaddr_in)` | Connect to an IPv4 peer |
| `pos_send` / `pos_recv` | Transfer stream bytes |
| `pos_shutdown(fd, SHUT_RDWR)` | Close the TCP stream |
| `pos_net_resolve(host, ipv4)` | Resolve an IPv4 A record using configured DNS |

Socket addresses use the proshivkaOS ABI layout `struct pos_sockaddr_in`.
The `sin_port` field is **host byte order**; the TCP implementation encodes it
onto the wire. This is not yet a Linux-compatible `sockaddr_in` ABI.

The current TCP implementation in `net/tcp.c` has a single global control
block. Therefore only one TCP stream can be open system-wide at a time (file
descriptor duplicates and forked references share that stream). There is no
IPv6, UDP socket API, `listen`/`accept`, independent concurrent connections,
or nonblocking connect. `send` is synchronous; `O_NONBLOCK` / `MSG_DONTWAIT`
currently affect receive readiness only, and nonblocking send returns `EAGAIN`.

## Userland libraries

Build with:

```sh
make ARCH=x86_64 userland-libs
make ARCH=x86_64 user-abi-check
make ARCH=x86_64 userland-net-check
make ARCH=x86_64 test-userland-libs
```

Artifacts are written to `build/userland-x86_64/lib/`:

- `libjson.a`
- `libini.a`
- `libwebsocket.a`
- `libtls.a`
- `libnet.a`

Include headers from `userland/include/proshivkaos/`. A client using WebSocket
should link `libnet.a`, `libwebsocket.a`, and (for WSS) `libtls.a` in that
order, followed by `libjson.a` / `libini.a` if used and any future C runtime
libraries if required by the app. For example:

```sh
-Lbuild/userland-x86_64/lib -lnet -lwebsocket -ltls -ljson -lini
```
The current WebSocket implementation contains local freestanding string
helpers and does not need an external libc for these functions.

## Plain WebSocket example

```c
#include <proshivkaos/net.h>

static pos_net_stream_t stream = { .fd = -1 };
static pos_ws_t websocket;

int connect_ws(const char *host) {
    pos_ws_io_t io;
    int rc = pos_net_connect_host(&stream, host, 80);
    if (rc < 0) return rc;
    pos_net_stream_ws_io(&stream, &io);
    return pos_ws_handshake(&websocket, &io, host, 80, "/ws", 10000);
}
```

For `wss://`, connect the TCP stream on port 443, initialize a TLS I/O table
with `pos_net_stream_tls_io()`, create a TLS session using
`pos_tls_connect_unverified()`, then use `pos_net_wss_ws_io()` and
`pos_ws_handshake()`. The TLS state is large, so keep it in static or heap
storage rather than on a small application stack:

```c
static pos_net_stream_t stream = { .fd = -1 };
static pos_tls_conn_t tls_session;
static pos_net_wss_adapter_t wss_adapter;
static pos_ws_t websocket;

int connect_wss(const char *host) {
    pos_tls_io_t tls_io;
    pos_ws_io_t ws_io;
    int rc = pos_net_connect_host(&stream, host, 443);
    if (rc < 0) return rc;
    pos_net_stream_tls_io(&stream, &tls_io);
    rc = pos_tls_connect_unverified(&tls_session, &tls_io, host);
    if (rc != POS_TLS_OK) {
        pos_net_stream_close(&stream);
        return rc;
    }
    wss_adapter.stream = &stream;
    wss_adapter.tls = &tls_session;
    pos_net_wss_ws_io(&wss_adapter, &ws_io);
    return pos_ws_handshake(&websocket, &ws_io, host, 443, "/ws", 10000);
}
```

## TLS security status — important

The existing `net/tls.c` client negotiates TLS 1.3 and verifies record
AEAD/Finished data, but it does **not** validate the server's certificate
chain, certificate signature, trust root, or hostname. A successful handshake
therefore does not authenticate the server and is vulnerable to an active
man-in-the-middle. The userland API is deliberately named
`pos_tls_connect_unverified()` to make this limitation visible. It is for
protocol development and isolated test environments only; do not use it for
passwords, tokens, private messages, or other sensitive information. A
certificate-validation subsystem and trusted CA store are required before
WSS can be considered production-safe.

## Runtime prerequisites

The network interface must already be initialized and the network layer must
have valid IPv4 configuration (address, route/gateway, and DNS server where
name resolution is needed). This library does not initialize the NIC or run
DHCP itself. The first implementation targets the x86_64 user ABI only.
